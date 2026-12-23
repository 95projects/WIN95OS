/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef PDF_COLOR_H
#define PDF_COLOR_H
/*
 * pdf_color.h — PDF-Funktionen (Typ 0, 2, 3, 4) und Farbraeume
 *   DeviceGray/RGB/CMYK, CalGray/CalRGB, Lab, ICCBased (ueber N), Indexed, Separation, DeviceN, Pattern.
 */
#include "pdf_obj.h"
#include "pdf_raster.h"

/* ───────── Funktionen ───────── */
enum { PFN_SAMPLED = 0, PFN_EXP = 2, PFN_STITCH = 3, PFN_PS = 4 };
enum { PSO_NUM = 0, PSO_JZ, PSO_JMP, PSO_ABS, PSO_ADD, PSO_ATAN, PSO_CEIL, PSO_COS, PSO_CVI, PSO_CVR, PSO_DIV, PSO_EXP, PSO_FLOOR, PSO_IDIV, PSO_LN, PSO_LOG,
       PSO_MOD, PSO_MUL, PSO_NEG, PSO_ROUND, PSO_SIN, PSO_SQRT, PSO_SUB, PSO_TRUNC, PSO_AND, PSO_BITSHIFT, PSO_EQ, PSO_FALSE, PSO_GE, PSO_GT, PSO_LE, PSO_LT,
       PSO_NE, PSO_NOT, PSO_OR, PSO_TRUE, PSO_XOR, PSO_COPY, PSO_DUP, PSO_EXCH, PSO_INDEX, PSO_POP, PSO_ROLL };
typedef struct { uint8_t op; int32_t tgt; double v; } pdf_psop;
typedef struct pdf_fn {
    int type, m, n;
    double dom[16], rng[64]; int hat_rng;
    /* sampled */
    int size[8], bps; double enc[16], dec[64]; const uint8_t* samples; uint64_t nsamples;
    /* exp */
    double c0[32], c1[32], N;
    /* stitch */
    struct pdf_fn** fns; int nf; double bounds[32], senc[64];
    /* ps */
    pdf_psop* code; int ncode;
} pdf_fn;

static double pdf_fn_clamp(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }
static double pdf_arr_num(pdf_doc* D, pdf_o* a, uint32_t i, double def) { return pdf_zahl(pdf_get(D, pdf_aget(D, a, i)), def); }
static int pdf_arr_lies(pdf_doc* D, pdf_o* a, double* out, int max) {
    a = pdf_get(D, a); if (!a || a->t != PO_ARR) return 0;
    int n = (int)a->n; if (n > max) n = max;
    for (int i = 0; i < n; i++) out[i] = pdf_arr_num(D, a, (uint32_t)i, 0);
    return n;
}

typedef struct { const uint8_t* p; size_t n, i; pdf_psop* code; int nc, cap; int fail; } pdf_pslex;
static int pdf_ps_op_name(const char* s) {
    static const char* const N[] = { "", "", "", "abs", "add", "atan", "ceiling", "cos", "cvi", "cvr", "div", "exp", "floor", "idiv", "ln", "log", "mod", "mul", "neg", "round", "sin", "sqrt", "sub", "truncate",
        "and", "bitshift", "eq", "false", "ge", "gt", "le", "lt", "ne", "not", "or", "true", "xor", "copy", "dup", "exch", "index", "pop", "roll" };
    for (int i = 3; i <= PSO_ROLL; i++) if (pdf_seq(s, N[i])) return i;
    return -1;
}
static int pdf_ps_tok(pdf_pslex* L, char* buf, int max) {
    while (L->i < L->n && pdf_ws(L->p[L->i])) L->i++;
    if (L->i >= L->n) return 0;
    int c = L->p[L->i];
    if (c == '{' || c == '}') { buf[0] = (char)c; buf[1] = 0; L->i++; return 1; }
    int l = 0;
    while (L->i < L->n && !pdf_ws(L->p[L->i]) && L->p[L->i] != '{' && L->p[L->i] != '}') { if (l < max - 1) buf[l++] = (char)L->p[L->i]; L->i++; }
    buf[l] = 0; return 1;
}
static void pdf_ps_emit(pdf_pslex* L, int op, int tgt, double v) {
    if (L->nc >= L->cap) { L->fail = 1; return; }
    L->code[L->nc].op = (uint8_t)op; L->code[L->nc].tgt = tgt; L->code[L->nc].v = v; L->nc++;
}
static double pdf_ps_zahl(const char* s, int* ok) {
    int i = 0, neg = 0; double v = 0, fr = 0, sc = 1; int got = 0; *ok = 0;
    if (s[i] == '-') { neg = 1; i++; } else if (s[i] == '+') i++;
    while (s[i] >= '0' && s[i] <= '9') { v = v * 10 + (s[i] - '0'); i++; got = 1; }
    if (s[i] == '.') { i++; while (s[i] >= '0' && s[i] <= '9') { sc /= 10; fr += (s[i] - '0') * sc; i++; got = 1; } }
    if (s[i] || !got) return 0;
    *ok = 1; return neg ? -(v + fr) : (v + fr);
}
/* Block bis zur schliessenden Klammer uebersetzen (die oeffnende wurde schon gelesen) */
static void pdf_ps_block(pdf_pslex* L, int tiefe) {
    char t[32];
    while (!L->fail && pdf_ps_tok(L, t, 32)) {
        if (t[0] == '}' && !t[1]) return;
        if (t[0] == '{' && !t[1]) {
            if (tiefe > 24) { L->fail = 1; return; }
            int jz = L->nc; pdf_ps_emit(L, PSO_JZ, 0, 0);
            pdf_ps_block(L, tiefe + 1);
            /* naechstes Token: "{" (ifelse) oder "if" */
            size_t save = L->i; char t2[32];
            if (!pdf_ps_tok(L, t2, 32)) { L->fail = 1; return; }
            if (t2[0] == '{' && !t2[1]) {
                int jm = L->nc; pdf_ps_emit(L, PSO_JMP, 0, 0);
                L->code[jz].tgt = L->nc;
                pdf_ps_block(L, tiefe + 1);
                L->code[jm].tgt = L->nc;
                if (!pdf_ps_tok(L, t2, 32)) { L->fail = 1; return; }   /* "ifelse" */
            } else { L->code[jz].tgt = L->nc; (void)save; }
            continue;
        }
        int ok; double v = pdf_ps_zahl(t, &ok);
        if (ok) { pdf_ps_emit(L, PSO_NUM, 0, v); continue; }
        int op = pdf_ps_op_name(t);
        if (op >= 0) pdf_ps_emit(L, op, 0, 0);
        else if (pdf_seq(t, "if") || pdf_seq(t, "ifelse")) { /* ignoriert */ }
        else L->fail = 1;
    }
}
static int pdf_ps_run(const pdf_fn* f, const double* in, double* out) {
    double st[110]; int sp = 0;
    for (int i = 0; i < f->m && sp < 100; i++) st[sp++] = in[i];
    int pc = 0, steps = 0;
    while (pc < f->ncode && steps++ < 20000) {
        const pdf_psop* o = &f->code[pc++];
        switch (o->op) {
        case PSO_NUM: if (sp < 100) st[sp++] = o->v; break;
        case PSO_JZ: if (sp < 1) return 0; sp--; if (st[sp] == 0) pc = o->tgt; break;
        case PSO_JMP: pc = o->tgt; break;
        case PSO_TRUE: if (sp < 100) st[sp++] = 1; break;
        case PSO_FALSE: if (sp < 100) st[sp++] = 0; break;
        case PSO_ABS: if (sp < 1) return 0; st[sp - 1] = pm_abs(st[sp - 1]); break;
        case PSO_NEG: if (sp < 1) return 0; st[sp - 1] = -st[sp - 1]; break;
        case PSO_CEIL: if (sp < 1) return 0; st[sp - 1] = pm_ceil(st[sp - 1]); break;
        case PSO_FLOOR: if (sp < 1) return 0; st[sp - 1] = pm_floor(st[sp - 1]); break;
        case PSO_ROUND: if (sp < 1) return 0; st[sp - 1] = pm_floor(st[sp - 1] + 0.5); break;
        case PSO_TRUNC: case PSO_CVI: if (sp < 1) return 0; st[sp - 1] = (double)(int64_t)st[sp - 1]; break;
        case PSO_CVR: break;
        case PSO_SQRT: if (sp < 1) return 0; st[sp - 1] = pm_sqrt(st[sp - 1]); break;
        case PSO_SIN: if (sp < 1) return 0; st[sp - 1] = pm_sin(st[sp - 1] * 3.14159265358979323846 / 180); break;
        case PSO_COS: if (sp < 1) return 0; st[sp - 1] = pm_cos(st[sp - 1] * 3.14159265358979323846 / 180); break;
        case PSO_LN: if (sp < 1) return 0; st[sp - 1] = st[sp - 1] > 0 ? pm_log(st[sp - 1]) : 0; break;
        case PSO_LOG: if (sp < 1) return 0; st[sp - 1] = st[sp - 1] > 0 ? pm_log(st[sp - 1]) / 2.302585092994046 : 0; break;
        case PSO_NOT: if (sp < 1) return 0; { double v = st[sp - 1]; st[sp - 1] = (v == 0 || v == 1) ? (v == 0) : (double)(~(int64_t)v); } break;
        case PSO_ADD: if (sp < 2) return 0; st[sp - 2] += st[sp - 1]; sp--; break;
        case PSO_SUB: if (sp < 2) return 0; st[sp - 2] -= st[sp - 1]; sp--; break;
        case PSO_MUL: if (sp < 2) return 0; st[sp - 2] *= st[sp - 1]; sp--; break;
        case PSO_DIV: if (sp < 2) return 0; st[sp - 2] = st[sp - 1] != 0 ? st[sp - 2] / st[sp - 1] : 0; sp--; break;
        case PSO_IDIV: if (sp < 2) return 0; { int64_t b = (int64_t)st[sp - 1]; st[sp - 2] = b ? (double)((int64_t)st[sp - 2] / b) : 0; } sp--; break;
        case PSO_MOD: if (sp < 2) return 0; { int64_t b = (int64_t)st[sp - 1]; st[sp - 2] = b ? (double)((int64_t)st[sp - 2] % b) : 0; } sp--; break;
        case PSO_EXP: if (sp < 2) return 0; st[sp - 2] = pm_pow(st[sp - 2], st[sp - 1]); sp--; break;
        case PSO_ATAN: if (sp < 2) return 0; { double a = pm_atan2(st[sp - 2], st[sp - 1]) * 180 / 3.14159265358979323846; if (a < 0) a += 360; st[sp - 2] = a; } sp--; break;
        case PSO_AND: if (sp < 2) return 0; st[sp - 2] = (double)((int64_t)st[sp - 2] & (int64_t)st[sp - 1]); sp--; break;
        case PSO_OR: if (sp < 2) return 0; st[sp - 2] = (double)((int64_t)st[sp - 2] | (int64_t)st[sp - 1]); sp--; break;
        case PSO_XOR: if (sp < 2) return 0; st[sp - 2] = (double)((int64_t)st[sp - 2] ^ (int64_t)st[sp - 1]); sp--; break;
        case PSO_BITSHIFT: if (sp < 2) return 0; { int64_t v = (int64_t)st[sp - 2]; int s = (int)st[sp - 1]; st[sp - 2] = (double)(s >= 0 ? (s < 62 ? v << s : 0) : (-s < 62 ? v >> -s : 0)); } sp--; break;
        case PSO_EQ: if (sp < 2) return 0; st[sp - 2] = st[sp - 2] == st[sp - 1]; sp--; break;
        case PSO_NE: if (sp < 2) return 0; st[sp - 2] = st[sp - 2] != st[sp - 1]; sp--; break;
        case PSO_GE: if (sp < 2) return 0; st[sp - 2] = st[sp - 2] >= st[sp - 1]; sp--; break;
        case PSO_GT: if (sp < 2) return 0; st[sp - 2] = st[sp - 2] > st[sp - 1]; sp--; break;
        case PSO_LE: if (sp < 2) return 0; st[sp - 2] = st[sp - 2] <= st[sp - 1]; sp--; break;
        case PSO_LT: if (sp < 2) return 0; st[sp - 2] = st[sp - 2] < st[sp - 1]; sp--; break;
        case PSO_POP: if (sp < 1) return 0; sp--; break;
        case PSO_DUP: if (sp < 1 || sp >= 100) return 0; st[sp] = st[sp - 1]; sp++; break;
        case PSO_EXCH: if (sp < 2) return 0; { double t = st[sp - 1]; st[sp - 1] = st[sp - 2]; st[sp - 2] = t; } break;
        case PSO_COPY: if (sp < 1) return 0; { int n = (int)st[--sp]; if (n < 0 || n > sp || sp + n > 100) return 0; for (int i = 0; i < n; i++) st[sp + i] = st[sp - n + i]; sp += n; } break;
        case PSO_INDEX: if (sp < 1) return 0; { int n = (int)st[sp - 1]; if (n < 0 || n >= sp - 1) return 0; st[sp - 1] = st[sp - 2 - n]; } break;
        case PSO_ROLL: if (sp < 2) return 0; { int j = (int)st[sp - 1], n = (int)st[sp - 2]; sp -= 2; if (n < 0 || n > sp) return 0; if (n > 0) { double tmp[100]; j = ((j % n) + n) % n; for (int i = 0; i < n; i++) tmp[(i + j) % n] = st[sp - n + i]; for (int i = 0; i < n; i++) st[sp - n + i] = tmp[i]; } } break;
        default: return 0;
        }
    }
    int n = f->n;
    for (int i = 0; i < n; i++) { int k = sp - n + i; out[i] = (k >= 0 && k < sp) ? st[k] : 0; }
    return 1;
}

static pdf_fn* pdf_fn_parse(pdf_doc* D, pdf_o* o, int tiefe) {
    o = pdf_get(D, o);
    if (!o || tiefe > 8) return 0;
    pdf_o* dict = o;
    if (o->t != PO_DICT && o->t != PO_STREAM) return 0;
    int type = (int)pdf_int(pdf_get(D, pdf_dget(D, dict, "FunctionType")), -1);
    pdf_fn* f = (pdf_fn*)pdf_dauer_alloc(&D->mem, sizeof(pdf_fn)); if (!f) return 0;
    pdf_zero(f, sizeof *f);
    f->type = type;
    int nd = pdf_arr_lies(D, pdf_dget(D, dict, "Domain"), f->dom, 16); f->m = nd / 2;
    int nr = pdf_arr_lies(D, pdf_dget(D, dict, "Range"), f->rng, 64); f->hat_rng = nr > 0; f->n = nr / 2;
    if (f->m < 1) f->m = 1;
    if (f->m > 8) return 0;
    if (type == 2) {
        int n0 = pdf_arr_lies(D, pdf_dget(D, dict, "C0"), f->c0, 32), n1 = pdf_arr_lies(D, pdf_dget(D, dict, "C1"), f->c1, 32);
        if (n0 == 0) { f->c0[0] = 0; n0 = 1; } if (n1 == 0) { f->c1[0] = 1; n1 = 1; }
        f->n = n0 < n1 ? n0 : n1; f->N = pdf_zahl(pdf_get(D, pdf_dget(D, dict, "N")), 1);
        return f;
    }
    if (type == 3) {
        pdf_o* fa = pdf_get(D, pdf_dget(D, dict, "Functions"));
        if (!fa || fa->t != PO_ARR || fa->n < 1 || fa->n > 32) return 0;
        f->nf = (int)fa->n;
        f->fns = (pdf_fn**)pdf_dauer_alloc(&D->mem, sizeof(pdf_fn*) * (size_t)f->nf); if (!f->fns) return 0;
        for (int i = 0; i < f->nf; i++) { f->fns[i] = pdf_fn_parse(D, pdf_aget(D, fa, (uint32_t)i), tiefe + 1); if (!f->fns[i]) return 0; }
        pdf_arr_lies(D, pdf_dget(D, dict, "Bounds"), f->bounds, 32);
        pdf_arr_lies(D, pdf_dget(D, dict, "Encode"), f->senc, 64);
        f->n = f->fns[0]->n;
        return f;
    }
    if (type == 0 && o->t == PO_STREAM) {
        double sz[8]; int ns = pdf_arr_lies(D, pdf_dget(D, dict, "Size"), sz, 8);
        if (ns < f->m) return 0;
        for (int i = 0; i < f->m; i++) { f->size[i] = (int)sz[i]; if (f->size[i] < 1) return 0; }
        f->bps = (int)pdf_int(pdf_get(D, pdf_dget(D, dict, "BitsPerSample")), 8);
        if (f->n < 1) return 0;
        if (pdf_arr_lies(D, pdf_dget(D, dict, "Encode"), f->enc, 16) < 2 * f->m) for (int i = 0; i < f->m; i++) { f->enc[2 * i] = 0; f->enc[2 * i + 1] = f->size[i] - 1; }
        if (pdf_arr_lies(D, pdf_dget(D, dict, "Decode"), f->dec, 64) < 2 * f->n) for (int i = 0; i < 2 * f->n; i++) f->dec[i] = f->rng[i];
        uint8_t* mk = pdf_temp_marke(&D->mem);
        size_t l; const uint8_t* d = pdf_stream_decode(D, o, &l, 0, 0);
        if (!d) { pdf_temp_zurueck(&D->mem, mk); return 0; }
        uint8_t* c = (uint8_t*)pdf_dauer_alloc(&D->mem, l + 8);
        if (!c) { pdf_temp_zurueck(&D->mem, mk); return 0; }
        pdf_copy(c, d, l); pdf_temp_zurueck(&D->mem, mk);
        f->samples = c; f->nsamples = l;
        return f;
    }
    if (type == 4 && o->t == PO_STREAM) {
        uint8_t* mk = pdf_temp_marke(&D->mem);
        size_t l; const uint8_t* d = pdf_stream_decode(D, o, &l, 0, 0);
        if (!d) { pdf_temp_zurueck(&D->mem, mk); return 0; }
        pdf_pslex L; L.p = d; L.n = l; L.i = 0; L.nc = 0; L.cap = (int)(l / 2 + 16); L.fail = 0;
        L.code = (pdf_psop*)pdf_temp_alloc(&D->mem, sizeof(pdf_psop) * (size_t)L.cap);
        if (!L.code) { pdf_temp_zurueck(&D->mem, mk); return 0; }
        char t[32];
        if (!pdf_ps_tok(&L, t, 32) || t[0] != '{') { pdf_temp_zurueck(&D->mem, mk); return 0; }
        pdf_ps_block(&L, 0);
        if (L.fail) { pdf_temp_zurueck(&D->mem, mk); return 0; }
        pdf_psop* c = (pdf_psop*)pdf_dauer_alloc(&D->mem, sizeof(pdf_psop) * (size_t)(L.nc + 1));
        if (!c) { pdf_temp_zurueck(&D->mem, mk); return 0; }
        pdf_copy(c, L.code, sizeof(pdf_psop) * (size_t)L.nc);
        pdf_temp_zurueck(&D->mem, mk);
        f->code = c; f->ncode = L.nc;
        return f;
    }
    return 0;
}
static double pdf_fn_sample(const pdf_fn* f, uint64_t idx, int comp) {
    uint64_t bit = (idx * (uint64_t)f->n + (uint64_t)comp) * (uint64_t)f->bps;
    uint64_t by = bit >> 3;
    if (by >= f->nsamples) return 0;
    uint32_t v = 0; int bps = f->bps;
    if (bps == 8) v = f->samples[by];
    else if (bps == 16) v = by + 1 < f->nsamples ? ((uint32_t)f->samples[by] << 8) | f->samples[by + 1] : 0;
    else if (bps == 32) v = by + 3 < f->nsamples ? ((uint32_t)f->samples[by] << 24) | ((uint32_t)f->samples[by + 1] << 16) | ((uint32_t)f->samples[by + 2] << 8) | f->samples[by + 3] : 0;
    else if (bps < 8) { int sh = 8 - bps - (int)(bit & 7); v = (f->samples[by] >> sh) & ((1u << bps) - 1); }
    else { /* 12, 24 */
        for (int i = 0; i < bps; i++) { uint64_t b = bit + (uint64_t)i; uint64_t by2 = b >> 3; if (by2 >= f->nsamples) break; v = (v << 1) | ((f->samples[by2] >> (7 - (b & 7))) & 1); }
    }
    double mx = bps >= 32 ? 4294967295.0 : (double)((1ull << bps) - 1);
    return (double)v / mx;
}
static void pdf_fn_eval(const pdf_fn* f, const double* in, double* out) {
    double x[8];
    int m = f->m;
    for (int i = 0; i < m; i++) { double lo = f->dom[2 * i], hi = f->dom[2 * i + 1]; double v = in[i]; if (hi >= lo) v = pdf_fn_clamp(v, lo, hi); x[i] = v; }
    int n = f->n;
    switch (f->type) {
    case 2: {
        double t = x[0];
        double p = f->N == 1 ? t : (t <= 0 && f->N != (int)f->N ? 0 : pm_pow(t, f->N));
        for (int i = 0; i < n; i++) out[i] = f->c0[i] + p * (f->c1[i] - f->c0[i]);
        break; }
    case 3: {
        double t = x[0]; int k = 0;
        while (k < f->nf - 1 && t >= f->bounds[k]) k++;
        double lo = k == 0 ? f->dom[0] : f->bounds[k - 1], hi = k == f->nf - 1 ? f->dom[1] : f->bounds[k];
        double e0 = f->senc[2 * k], e1 = f->senc[2 * k + 1];
        double u = hi != lo ? e0 + (t - lo) * (e1 - e0) / (hi - lo) : e0;
        pdf_fn_eval(f->fns[k], &u, out); break; }
    case 0: {
        double e[8]; int i0[8]; double fr[8];
        for (int i = 0; i < m; i++) {
            double d0 = f->dom[2 * i], d1 = f->dom[2 * i + 1];
            double v = d1 != d0 ? f->enc[2 * i] + (x[i] - d0) * (f->enc[2 * i + 1] - f->enc[2 * i]) / (d1 - d0) : f->enc[2 * i];
            v = pdf_fn_clamp(v, 0, f->size[i] - 1); e[i] = v;
            int k = (int)v; if (k >= f->size[i] - 1) k = f->size[i] - 2; if (k < 0) k = 0;
            i0[i] = k; fr[i] = f->size[i] > 1 ? v - k : 0;
        }
        for (int c = 0; c < n; c++) {
            double acc = 0;
            int corners = 1 << m;
            for (int cr = 0; cr < corners; cr++) {
                double wgt = 1; uint64_t idx = 0, stride = 1;
                for (int i = 0; i < m; i++) {
                    int bitv = (cr >> i) & 1; int pos = i0[i] + bitv; if (pos >= f->size[i]) pos = f->size[i] - 1;
                    wgt *= bitv ? fr[i] : 1 - fr[i]; idx += (uint64_t)pos * stride; stride *= (uint64_t)f->size[i];
                }
                if (wgt != 0) acc += wgt * pdf_fn_sample(f, idx, c);
            }
            out[c] = f->dec[2 * c] + acc * (f->dec[2 * c + 1] - f->dec[2 * c]);
        }
        break; }
    case 4: if (!pdf_ps_run(f, x, out)) for (int i = 0; i < n; i++) out[i] = 0; break;
    default: for (int i = 0; i < n; i++) out[i] = 0;
    }
    if (f->hat_rng) for (int i = 0; i < n; i++) out[i] = pdf_fn_clamp(out[i], f->rng[2 * i], f->rng[2 * i + 1]);
}

/* ───────── Farbraeume ───────── */
enum { CS_GRAY = 1, CS_RGB, CS_CMYK, CS_LAB, CS_INDEXED, CS_SEP, CS_PATTERN };
typedef struct pdf_cs {
    uint8_t t, n, is_none, is_all;
    struct pdf_cs* base;
    int hival; const uint8_t* lookup; uint32_t lookup_n;
    pdf_fn** fns; int nfn;           /* Tint-Transformation (eine Funktion mit n Ausgaben oder mehrere) */
    double wp[3], rng[4];
    double gamma[3], mat[9]; uint8_t cal;
} pdf_cs;

typedef struct { pdf_o* key; pdf_cs* cs; } pdf_cscache_e;
#define PDF_CSCACHE 128
typedef struct { pdf_cscache_e e[PDF_CSCACHE]; int n; } pdf_cscache;

static pdf_cs pdf_cs_gray = { CS_GRAY, 1, 0, 0, 0, 0, 0, 0, 0, 0, { 0 }, { 0 }, { 0 }, { 0 }, 0 };
static pdf_cs pdf_cs_rgb = { CS_RGB, 3, 0, 0, 0, 0, 0, 0, 0, 0, { 0 }, { 0 }, { 0 }, { 0 }, 0 };
static pdf_cs pdf_cs_cmyk = { CS_CMYK, 4, 0, 0, 0, 0, 0, 0, 0, 0, { 0 }, { 0 }, { 0 }, { 0 }, 0 };
static pdf_cs pdf_cs_pattern = { CS_PATTERN, 0, 0, 0, 0, 0, 0, 0, 0, 0, { 0 }, { 0 }, { 0 }, { 0 }, 0 };

static pdf_cs* pdf_cs_laden(pdf_doc* D, pdf_cscache* C, pdf_o* o, pdf_o* res, int tiefe);

static pdf_cs* pdf_cs_name(const char* n) {
    if (pdf_seq(n, "DeviceGray") || pdf_seq(n, "G") || pdf_seq(n, "CalGray")) return &pdf_cs_gray;
    if (pdf_seq(n, "DeviceRGB") || pdf_seq(n, "RGB") || pdf_seq(n, "CalRGB")) return &pdf_cs_rgb;
    if (pdf_seq(n, "DeviceCMYK") || pdf_seq(n, "CMYK")) return &pdf_cs_cmyk;
    if (pdf_seq(n, "Pattern")) return &pdf_cs_pattern;
    return 0;
}
static pdf_cs* pdf_cs_laden(pdf_doc* D, pdf_cscache* C, pdf_o* o, pdf_o* res, int tiefe) {
    if (tiefe > 6) return 0;
    pdf_o* orig = o;
    o = pdf_get(D, o);
    if (!o) return 0;
    if (o->t == PO_NAME) {
        const char* n = (const char*)o->u.s;
        pdf_cs* c = pdf_cs_name(n); if (c) return c;
        if (res) {
            pdf_o* csd = pdf_get(D, pdf_dget(D, res, "ColorSpace"));
            if (csd && csd->t == PO_DICT) { pdf_o* e = pdf_dget(D, csd, n); if (e) { pdf_o* ev = pdf_get(D, e); if (ev == o) return 0; return pdf_cs_laden(D, C, e, 0, tiefe + 1); } }
        }
        return 0;
    }
    if (o->t != PO_ARR || o->n < 1) return 0;
    for (int i = 0; i < C->n; i++) if (C->e[i].key == o) return C->e[i].cs;
    (void)orig;
    pdf_o* h = pdf_get(D, pdf_aget(D, o, 0));
    if (!h || h->t != PO_NAME) return 0;
    const char* hn = (const char*)h->u.s;
    pdf_cs* r = 0;
    if (pdf_seq(hn, "DeviceGray") || pdf_seq(hn, "G")) return &pdf_cs_gray;
    if (pdf_seq(hn, "DeviceRGB") || pdf_seq(hn, "RGB")) return &pdf_cs_rgb;
    if (pdf_seq(hn, "DeviceCMYK") || pdf_seq(hn, "CMYK")) return &pdf_cs_cmyk;
    pdf_cs* s = 0;
    if (!(pdf_seq(hn, "CalGray") || pdf_seq(hn, "CalRGB") || pdf_seq(hn, "ICCBased"))) {
        s = (pdf_cs*)pdf_dauer_alloc(&D->mem, sizeof(pdf_cs)); if (!s) return 0;
        pdf_zero(s, sizeof *s);
    }
    if (pdf_seq(hn, "CalGray")) { r = &pdf_cs_gray; }
    else if (pdf_seq(hn, "CalRGB")) { r = &pdf_cs_rgb; }
    else if (pdf_seq(hn, "Lab")) {
        pdf_o* d = pdf_get(D, pdf_aget(D, o, 1));
        s->t = CS_LAB; s->n = 3; s->wp[0] = 0.9505; s->wp[1] = 1; s->wp[2] = 1.089; s->rng[0] = -100; s->rng[1] = 100; s->rng[2] = -100; s->rng[3] = 100;
        if (d && d->t == PO_DICT) { pdf_arr_lies(D, pdf_dget(D, d, "WhitePoint"), s->wp, 3); pdf_arr_lies(D, pdf_dget(D, d, "Range"), s->rng, 4); }
        r = s;
    } else if (pdf_seq(hn, "ICCBased")) {
        pdf_o* st = pdf_get(D, pdf_aget(D, o, 1));
        int n = 3;
        if (st && (st->t == PO_STREAM || st->t == PO_DICT)) n = (int)pdf_int(pdf_get(D, pdf_dget(D, st, "N")), 3);
        if (n == 1) r = &pdf_cs_gray; else if (n == 4) r = &pdf_cs_cmyk; else if (n == 3) r = &pdf_cs_rgb;
        else {
            pdf_o* alt = st ? pdf_dget(D, st, "Alternate") : 0;
            r = alt ? pdf_cs_laden(D, C, alt, res, tiefe + 1) : &pdf_cs_rgb;
        }
        if (st && (st->t == PO_STREAM || st->t == PO_DICT)) {
            pdf_o* alt = pdf_get(D, pdf_dget(D, st, "Alternate"));
            if (alt && n != 1 && n != 3 && n != 4) { pdf_cs* a2 = pdf_cs_laden(D, C, alt, res, tiefe + 1); if (a2) r = a2; }
            pdf_o* rg = pdf_get(D, pdf_dget(D, st, "Range")); (void)rg;
        }
    } else if (pdf_seq(hn, "Indexed") || pdf_seq(hn, "I")) {
        s->t = CS_INDEXED; s->n = 1;
        s->base = pdf_cs_laden(D, C, pdf_aget(D, o, 1), res, tiefe + 1);
        if (!s->base) s->base = &pdf_cs_rgb;
        s->hival = (int)pdf_int(pdf_get(D, pdf_aget(D, o, 2)), 255); if (s->hival > 255) s->hival = 255; if (s->hival < 0) s->hival = 0;
        pdf_o* lk = pdf_get(D, pdf_aget(D, o, 3));
        if (lk && lk->t == PO_STR) { s->lookup = lk->u.s; s->lookup_n = lk->n; }
        else if (lk && lk->t == PO_STREAM) {
            uint8_t* mk = pdf_temp_marke(&D->mem); size_t l; const uint8_t* d = pdf_stream_decode(D, lk, &l, 0, 0);
            if (d) { uint8_t* c = (uint8_t*)pdf_dauer_alloc(&D->mem, l + 4); if (c) { pdf_copy(c, d, l); s->lookup = c; s->lookup_n = (uint32_t)l; } }
            pdf_temp_zurueck(&D->mem, mk);
        }
        r = s;
    } else if (pdf_seq(hn, "Separation") || pdf_seq(hn, "DeviceN")) {
        int dn = pdf_seq(hn, "DeviceN");
        s->t = CS_SEP;
        pdf_o* nm = pdf_get(D, pdf_aget(D, o, 1));
        if (dn && nm && nm->t == PO_ARR) { s->n = (uint8_t)(nm->n > 32 ? 32 : nm->n); int allnone = 1; for (uint32_t i = 0; i < nm->n; i++) { pdf_o* e = pdf_get(D, pdf_aget(D, nm, i)); if (!(e && e->t == PO_NAME && pdf_seq((const char*)e->u.s, "None"))) allnone = 0; } s->is_none = (uint8_t)allnone; }
        else { s->n = 1; if (nm && nm->t == PO_NAME) { s->is_none = pdf_seq((const char*)nm->u.s, "None"); s->is_all = pdf_seq((const char*)nm->u.s, "All"); } }
        s->base = pdf_cs_laden(D, C, pdf_aget(D, o, 2), res, tiefe + 1);
        if (!s->base) s->base = &pdf_cs_gray;
        pdf_fn* f = pdf_fn_parse(D, pdf_aget(D, o, 3), 0);
        if (f) { s->fns = (pdf_fn**)pdf_dauer_alloc(&D->mem, sizeof(pdf_fn*)); if (s->fns) { s->fns[0] = f; s->nfn = 1; } }
        r = s;
    } else if (pdf_seq(hn, "Pattern")) {
        s->t = CS_PATTERN; s->n = 0;
        if (o->n > 1) s->base = pdf_cs_laden(D, C, pdf_aget(D, o, 1), res, tiefe + 1);
        r = s;
    }
    if (!r) return 0;
    if (C->n < PDF_CSCACHE) { C->e[C->n].key = o; C->e[C->n].cs = r; C->n++; }
    return r;
}
static int pdf_cs_ncomp(const pdf_cs* c) { return c ? c->n : 0; }
static void pdf_cs_anfang(const pdf_cs* c, double* out) {
    int n = c->n; if (n < 1) n = 1;
    for (int i = 0; i < n && i < 32; i++) out[i] = 0;
    if (c->t == CS_CMYK) out[3] = 1;
    if (c->t == CS_SEP) for (int i = 0; i < c->n; i++) out[i] = 1;
    if (c->t == CS_LAB) { out[0] = 0; out[1] = c->rng[0] > 0 ? c->rng[0] : 0; out[2] = c->rng[2] > 0 ? c->rng[2] : 0; }
}
static inline int pdf_cl255(double v) { return v <= 0 ? 0 : v >= 1 ? 255 : (int)(v * 255.0 + 0.5); }
static double pdf_srgb_gamma(double v) { if (v <= 0) return 0; if (v >= 1) return 1; return v <= 0.0031308 ? 12.92 * v : 1.055 * pm_pow(v, 1.0 / 2.4) - 0.055; }

/* CMYK -> sRGB: Polynomnaeherung eines SWOP-Profils (wie pdf.js), die reine K-Achse bleibt neutral grau */
static void pdf_cmyk_poly(double c, double m, double y, double k, double* r, double* g, double* b) {
    *r = 255 + c * (-4.387332384609988 * c + 54.48615194189176 * m + 18.82290502165302 * y + 212.25662451639585 * k - 285.2331026137004) +
         m * (1.7149763477362134 * m - 5.6096736904047315 * y - 17.873870861415444 * k - 5.497006427196366) +
         y * (-2.5217340131683033 * y - 21.248923337353073 * k + 17.5119270841813) + k * (-21.86122147463605 * k - 189.48180835922747);
    *g = 255 + c * (8.841041422036149 * c + 60.118027045597366 * m + 6.871425592049007 * y + 31.159100130055922 * k - 79.2970844816548) +
         m * (-15.310361306967817 * m + 17.575251261109482 * y + 131.35250912493976 * k - 190.9453302588951) +
         y * (4.444339102852739 * y + 9.8632861493405 * k - 24.86741582555878) + k * (-20.737325471181034 * k - 187.80453709719578);
    *b = 255 + c * (0.8842522430003296 * c + 8.078677503112928 * m + 30.89978309703729 * y - 0.23883238689178934 * k - 14.183576799673286) +
         m * (10.49593273432072 * m + 63.02378494754052 * y + 50.606957656360734 * k - 112.23884253719248) +
         y * (0.03296041114873217 * y + 115.60384449646641 * k - 193.58209356861505) + k * (-22.33816807309886 * k - 180.12613974708367);
}
static uint32_t pdf_cmyk_rgb(double c, double m, double y, double k) {
    c = c < 0 ? 0 : c > 1 ? 1 : c; m = m < 0 ? 0 : m > 1 ? 1 : m; y = y < 0 ? 0 : y > 1 ? 1 : y; k = k < 0 ? 0 : k > 1 ? 1 : k;
    double r, g, b, r0, g0, b0;
    pdf_cmyk_poly(c, m, y, k, &r, &g, &b);
    pdf_cmyk_poly(0, 0, 0, k, &r0, &g0, &b0);
    double kk = 255 * (1 - k);
    r += kk - r0; g += kk - g0; b += kk - b0;
    int ri = r <= 0 ? 0 : r >= 255 ? 255 : (int)(r + 0.5), gi = g <= 0 ? 0 : g >= 255 ? 255 : (int)(g + 0.5), bi = b <= 0 ? 0 : b >= 255 ? 255 : (int)(b + 0.5);
    return ((uint32_t)ri << 16) | ((uint32_t)gi << 8) | (uint32_t)bi;
}
/* Komponenten (0..1, bzw. Lab-Bereich) -> 0x00RRGGBB */
static uint32_t pdf_cs_rgbwert(const pdf_cs* c, const double* v) {
    if (!c) return 0;
    switch (c->t) {
    case CS_GRAY: { int g = pdf_cl255(v[0]); return ((uint32_t)g << 16) | ((uint32_t)g << 8) | (uint32_t)g; }
    case CS_RGB: return ((uint32_t)pdf_cl255(v[0]) << 16) | ((uint32_t)pdf_cl255(v[1]) << 8) | (uint32_t)pdf_cl255(v[2]);
    case CS_CMYK: return pdf_cmyk_rgb(v[0], v[1], v[2], v[3]);
    case CS_LAB: {
        double L = pdf_fn_clamp(v[0], 0, 100), a = pdf_fn_clamp(v[1], c->rng[0], c->rng[1]), b = pdf_fn_clamp(v[2], c->rng[2], c->rng[3]);
        double M = (L + 16) / 116, Lx = M + a / 500, Nz = M - b / 200;
        double X = Lx >= 6.0 / 29 ? Lx * Lx * Lx : 108.0 / 841 * (Lx - 4.0 / 29), Y = M >= 6.0 / 29 ? M * M * M : 108.0 / 841 * (M - 4.0 / 29), Z = Nz >= 6.0 / 29 ? Nz * Nz * Nz : 108.0 / 841 * (Nz - 4.0 / 29);
        X *= c->wp[0]; Y *= c->wp[1]; Z *= c->wp[2];
        /* D50 -> sRGB (Bradford-angepasst) */
        double r = 3.1338561 * X - 1.6168667 * Y - 0.4906146 * Z, g = -0.9787684 * X + 1.9161415 * Y + 0.0334540 * Z, bb = 0.0719453 * X - 0.2289914 * Y + 1.4052427 * Z;
        if (c->wp[0] > 0.93) { r = 3.2404542 * X - 1.5371385 * Y - 0.4985314 * Z; g = -0.9692660 * X + 1.8760108 * Y + 0.0415560 * Z; bb = 0.0556434 * X - 0.2040259 * Y + 1.0572252 * Z; }
        return ((uint32_t)pdf_cl255(pdf_srgb_gamma(r)) << 16) | ((uint32_t)pdf_cl255(pdf_srgb_gamma(g)) << 8) | (uint32_t)pdf_cl255(pdf_srgb_gamma(bb)); }
    case CS_INDEXED: {
        int idx = (int)(v[0] + 0.5); if (idx < 0) idx = 0; if (idx > c->hival) idx = c->hival;
        int nb = c->base ? c->base->n : 3; double comp[32];
        if (c->base && c->base->t == CS_LAB) { /* Lab: Bytes auf Bereich abbilden */ }
        for (int i = 0; i < nb && i < 32; i++) {
            uint32_t pos = (uint32_t)(idx * nb + i);
            double byte = pos < c->lookup_n ? c->lookup[pos] / 255.0 : 0;
            if (c->base && c->base->t == CS_LAB) { if (i == 0) byte *= 100; else byte = c->base->rng[2 * (i - 1)] + byte * (c->base->rng[2 * (i - 1) + 1] - c->base->rng[2 * (i - 1)]); }
            comp[i] = byte;
        }
        return pdf_cs_rgbwert(c->base, comp); }
    case CS_SEP: {
        if (!c->nfn) { int g = pdf_cl255(1 - v[0]); return ((uint32_t)g << 16) | ((uint32_t)g << 8) | (uint32_t)g; }
        double out[32]; for (int i = 0; i < 32; i++) out[i] = 0;
        pdf_fn_eval(c->fns[0], v, out);
        return pdf_cs_rgbwert(c->base, out); }
    }
    return 0;
}

#endif
