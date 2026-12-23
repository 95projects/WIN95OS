/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * WebAssembly: Interpreter fuer den von wasm.c uebersetzten Code.
 * Ein einziger Wertestapel (64-Bit-Slots) und ein Rahmenstapel; wasm->wasm-Aufrufe rekursieren nicht in C.
 */
#include "wasm.h"
#include "wasm_op.h"
#include <stdlib.h>
#include <string.h>

#define STAPEL_SLOTS (1u << 19)          /* 4 MiB */
#define FUEL_START 65536

struct rahmen { const uint32_t* pc; uint64_t* fp; struct wasm_inst* in; const struct wasm_funk* fk; };
static uint64_t* g_stapel = 0;
static struct rahmen* g_rahmen = 0;
static uint64_t* g_oben = 0;             /* erster freier Slot fuer geschachtelte Aufrufe */
static uint32_t g_nrahmen = 0;

void wasm_laufzeit_frei(void) { free(g_stapel); free(g_rahmen); g_stapel = 0; g_rahmen = 0; g_oben = 0; g_nrahmen = 0; }

/* ───── Zahlen ───── */
static inline float f32_von(uint64_t v) { union { uint32_t u; float f; } x; x.u = (uint32_t)v; return x.f; }
static inline double f64_von(uint64_t v) { union { uint64_t u; double f; } x; x.u = v; return x.f; }
static inline uint64_t von_f32(float f) { union { uint32_t u; float f; } x; x.f = f; return x.u; }
static inline uint64_t von_f64(double f) { union { uint64_t u; double f; } x; x.f = f; return x.u; }

static double f64_trunc(double x) {
    if (!(x == x)) return x + x;
    if (x >= 4503599627370496.0 || x <= -4503599627370496.0) return x;
    double t = (double)(int64_t)x;
    return __builtin_copysign(t, x);
}
static double f64_floor(double x) {
    if (!(x == x)) return x + x;
    if (x >= 4503599627370496.0 || x <= -4503599627370496.0) return x;
    double t = (double)(int64_t)x; if (t > x) t -= 1.0;
    return t == 0.0 ? __builtin_copysign(0.0, x) : t;
}
static double f64_ceil(double x) {
    if (!(x == x)) return x + x;
    if (x >= 4503599627370496.0 || x <= -4503599627370496.0) return x;
    double t = (double)(int64_t)x; if (t < x) t += 1.0;
    return t == 0.0 ? __builtin_copysign(0.0, x) : t;
}
static double f64_nearest(double x) {
    if (!(x == x)) return x + x;
    if (x >= 4503599627370496.0 || x <= -4503599627370496.0) return x;
    volatile double r;
    if (x >= 0) { r = x + 4503599627370496.0; r = r - 4503599627370496.0; }
    else { r = x - 4503599627370496.0; r = r + 4503599627370496.0; }
    return r == 0.0 ? __builtin_copysign(0.0, x) : r;
}
static float f32_trunc(float x) { return (float)f64_trunc((double)x); }
static float f32_floor(float x) { return (float)f64_floor((double)x); }
static float f32_ceil(float x) { return (float)f64_ceil((double)x); }
static float f32_nearest(float x) { return (float)f64_nearest((double)x); }
static float f32_min(float a, float b) {
    if (a != a || b != b) return a + b;
    if (a == b) { union { float f; uint32_t u; } x, y; x.f = a; y.f = b; x.u |= y.u; return x.f; }
    return a < b ? a : b;
}
static float f32_max(float a, float b) {
    if (a != a || b != b) return a + b;
    if (a == b) { union { float f; uint32_t u; } x, y; x.f = a; y.f = b; x.u &= y.u; return x.f; }
    return a > b ? a : b;
}
static double f64_min(double a, double b) {
    if (a != a || b != b) return a + b;
    if (a == b) { union { double f; uint64_t u; } x, y; x.f = a; y.f = b; x.u |= y.u; return x.f; }
    return a < b ? a : b;
}
static double f64_max(double a, double b) {
    if (a != a || b != b) return a + b;
    if (a == b) { union { double f; uint64_t u; } x, y; x.f = a; y.f = b; x.u &= y.u; return x.f; }
    return a > b ? a : b;
}
static int32_t sat_i32(double x) { if (x != x) return 0; if (x <= -2147483648.0) return INT32_MIN; if (x >= 2147483648.0) return INT32_MAX; return (int32_t)x; }
static uint32_t sat_u32(double x) { if (x != x || x <= 0) return 0; if (x >= 4294967296.0) return 0xFFFFFFFFu; return (uint32_t)(int64_t)x; }
static int64_t sat_i64(double x) { if (x != x) return 0; if (x <= -9223372036854775808.0) return INT64_MIN; if (x >= 9223372036854775808.0) return INT64_MAX; return (int64_t)x; }
static uint64_t u64_von_f64(double x) { if (x >= 9223372036854775808.0) return (uint64_t)(int64_t)(x - 9223372036854775808.0) + 0x8000000000000000ull; return (uint64_t)(int64_t)x; }
static uint64_t sat_u64(double x) { if (x != x || x <= 0) return 0; if (x >= 18446744073709551616.0) return ~0ull; return u64_von_f64(x); }

static uint32_t popc32(uint32_t x) { x = x - ((x >> 1) & 0x55555555u); x = (x & 0x33333333u) + ((x >> 2) & 0x33333333u); x = (x + (x >> 4)) & 0x0F0F0F0Fu; return (x * 0x01010101u) >> 24; }
static uint32_t popc64(uint64_t x) { return popc32((uint32_t)x) + popc32((uint32_t)(x >> 32)); }
static uint32_t clz32(uint32_t x) { return x ? (uint32_t)__builtin_clz(x) : 32; }
static uint32_t ctz32(uint32_t x) { return x ? (uint32_t)__builtin_ctz(x) : 32; }
static uint64_t clz64(uint64_t x) { return x ? (uint64_t)__builtin_clzll(x) : 64; }
static uint64_t ctz64(uint64_t x) { return x ? (uint64_t)__builtin_ctzll(x) : 64; }
static inline uint32_t rotl32(uint32_t x, uint32_t k) { k &= 31; return k ? (x << k) | (x >> (32 - k)) : x; }
static inline uint32_t rotr32(uint32_t x, uint32_t k) { k &= 31; return k ? (x >> k) | (x << (32 - k)) : x; }
static inline uint64_t rotl64(uint64_t x, uint64_t k) { k &= 63; return k ? (x << k) | (x >> (64 - k)) : x; }
static inline uint64_t rotr64(uint64_t x, uint64_t k) { k &= 63; return k ? (x >> k) | (x << (64 - k)) : x; }

#include "wasm_simd.h"

static void sets(char* d, int max, const char* s) { int i = 0; if (max < 1) return; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static uint32_t slots_summe(const uint8_t* t, uint32_t n) { uint32_t s = 0; for (uint32_t i = 0; i < n; i++) s += t[i] == WT_V128 ? 2 : 1; return s; }

static const char T_UNREACH[] = "unreachable";
static const char T_OOB[] = "memory access out of bounds";
static const char T_DIV0[] = "divide by zero";
static const char T_REM0[] = "remainder by zero";
static const char T_OVF[] = "divide result unrepresentable";
static const char T_FLOAT[] = "float unrepresentable in integer range";
static const char T_TABOOB[] = "table index is out of bounds";
static const char T_NULLFN[] = "null function or function signature mismatch";
static const char T_STACK[] = "Maximum call stack size exceeded";
static const char T_ZEIT[] = "execution time limit exceeded";
static const char T_TABELEM[] = "table access out of bounds";
static const char T_MEMOOB2[] = "memory access out of bounds";
static const char T_SPEICHER[] = "out of memory";

static int ausfuehren(struct wasm_funktion* f0, uint64_t* basis, const char** meldung);

int wasm_aufruf(struct wasm_funktion* f, const uint64_t* arg, uint64_t* res, char* fehler, int fmax) {
    if (!g_stapel) {
        g_stapel = (uint64_t*)malloc(STAPEL_SLOTS * 8);
        g_rahmen = (struct rahmen*)malloc((size_t)(wasm_aufruf_tiefe_max + 4) * sizeof(struct rahmen));
        if (!g_stapel || !g_rahmen) { free(g_stapel); free(g_rahmen); g_stapel = 0; g_rahmen = 0; sets(fehler, fmax, T_SPEICHER); return 1; }
        g_oben = g_stapel; g_nrahmen = 0;
    }
    uint32_t np = slots_summe(f->typ->par, f->typ->np), nr = slots_summe(f->typ->res, f->typ->nr);
    if (g_oben + np + nr + 64 > g_stapel + STAPEL_SLOTS) { sets(fehler, fmax, T_STACK); return 1; }
    uint64_t* basis = g_oben;
    for (uint32_t i = 0; i < np; i++) basis[i] = arg ? arg[i] : 0;
    const char* meld = 0;
    uint64_t* alt_oben = g_oben; uint32_t alt_n = g_nrahmen;
    int rc;
    if (f->host) {
        char t[200]; t[0] = 0;
        g_oben = basis + np + nr + 4;
        rc = f->host(f->nutzer, basis, basis, t, sizeof t);
        g_oben = alt_oben;
        if (rc) { sets(fehler, fmax, t[0] ? t : "host function failed"); return 1; }
    } else {
        rc = ausfuehren(f, basis, &meld);
        g_oben = alt_oben; g_nrahmen = alt_n;
        if (rc) { sets(fehler, fmax, meld ? meld : "trap"); return 1; }
    }
    for (uint32_t i = 0; i < nr; i++) if (res) res[i] = basis[i];
    return 0;
}

#define TRAP(m) do { *meldung = (m); goto fall; } while (0)
#define FUEL() do { if (--fuel <= 0) { fuel = FUEL_START; if (wasm_abbruch && wasm_abbruch(wasm_abbruch_nutzer)) TRAP(T_ZEIT); } } while (0)
#define MEMLADEN() do { mb = in->mem ? in->mem->daten : 0; msz = in->mem ? (uint64_t)in->mem->seiten * WASM_SEITE : 0; } while (0)

static int ausfuehren(struct wasm_funktion* f0, uint64_t* basis, const char** meldung) {
    struct wasm_inst* in = f0->inst;
    const struct wasm_funk* fk = &in->m->code[f0->idx];
    uint64_t* fp = basis;
    uint64_t* sp; uint64_t* opbase;
    const uint32_t* code = fk->code; const uint32_t* pc = code;
    uint8_t* mb; uint64_t msz;
    uint32_t nf0 = g_nrahmen;
    int fuel = FUEL_START;
    uint64_t* stapel_ende = g_stapel + STAPEL_SLOTS;
    uint32_t np0 = slots_summe(f0->typ->par, f0->typ->np);
    if (fp + fk->nslots_lok + fk->maxstack + 8 > stapel_ende) { *meldung = T_STACK; return 1; }
    for (uint32_t i = np0; i < fk->nslots_lok; i++) fp[i] = 0;
    sp = opbase = fp + fk->nslots_lok;
    MEMLADEN();

    for (;;) {
        uint32_t op = *pc++;
        switch (op) {
        case OP_UNREACHABLE: TRAP(T_UNREACH);
        case OP_IF: { uint32_t c = (uint32_t)*--sp; if (!c) pc = code + pc[0]; else pc++; break; }
        case OP_JMP: FUEL(); pc = code + pc[0]; break;
        case OP_BR: {
        do_br:
            FUEL();
            { uint32_t keep = pc[1]; uint64_t* dst = opbase + pc[2];
              if (keep && sp - keep != dst) memmove(dst, sp - keep, (size_t)keep * 8);
              sp = dst + keep; pc = code + pc[0]; }
            break; }
        case OP_BR_IF: { uint32_t c = (uint32_t)*--sp; if (c) goto do_br; pc += 3; break; }
        case OP_BR_TABLE: {
            uint32_t idx = (uint32_t)*--sp; uint32_t n = pc[0];
            pc += 1 + 3 * (idx < n ? idx : n);
            goto do_br; }
        case OP_RETURN: {
        do_return:
            {
                uint32_t rs = fk->rslots;
                if (rs && sp - rs != fp) memmove(fp, sp - rs, (size_t)rs * 8);
                sp = fp + rs;
            }
            if (g_nrahmen == nf0) return 0;
            { struct rahmen* r = &g_rahmen[--g_nrahmen];
              pc = r->pc; fp = r->fp; in = r->in; fk = r->fk; code = fk->code; opbase = fp + fk->nslots_lok; MEMLADEN(); }
            break; }
        case OP_CALL: case OP_CALL_INDIRECT: case OP_RETURN_CALL: case OP_RETURN_CALL_INDIRECT: {
            struct wasm_funktion* cf;
            int tail = op == OP_RETURN_CALL || op == OP_RETURN_CALL_INDIRECT;
            if (op == OP_CALL || op == OP_RETURN_CALL) { cf = in->funk[pc[0]]; pc++; }
            else {
                uint32_t ti = pc[0], tb = pc[1]; pc += 2;
                uint32_t ix = (uint32_t)*--sp; struct wasm_tabelle* t = in->tab[tb];
                if (ix >= t->n) TRAP(T_TABOOB);
                cf = (struct wasm_funktion*)(uintptr_t)t->el[ix];
                if (!cf) TRAP(T_NULLFN);
                if (cf->typ != &in->m->typ[ti] && !wasm_typ_gleich(cf->typ, &in->m->typ[ti])) TRAP(T_NULLFN);
            }
            FUEL();
            if (cf->host) {
                uint32_t nps = slots_summe(cf->typ->par, cf->typ->np);
                uint32_t nrs = slots_summe(cf->typ->res, cf->typ->nr);
                uint64_t* arg = sp - nps; char t[200]; t[0] = 0;
                uint64_t* alt_oben = g_oben;
                if (arg + nps + nrs + 64 > stapel_ende) TRAP(T_STACK);
                g_oben = arg + nps + nrs + 4;
                int rc = cf->host(cf->nutzer, arg, arg, t, sizeof t);
                g_oben = alt_oben;
                if (rc) { static char hm[200]; sets(hm, sizeof hm, t[0] ? t : "host function failed"); *meldung = hm; goto fall; }
                sp = arg + nrs; MEMLADEN();
                if (tail) goto do_return;
                break;
            }
            struct wasm_inst* cin = cf->inst; const struct wasm_funk* cfk = &cin->m->code[cf->idx];
            uint32_t nps = cfk->pslots;
            uint64_t* nfp = sp - nps;
            if (tail) {
                if (nps && nfp != fp) memmove(fp, nfp, (size_t)nps * 8);
                nfp = fp;
            } else {
                if (g_nrahmen >= wasm_aufruf_tiefe_max) TRAP(T_STACK);
            }
            if (nfp + cfk->nslots_lok + cfk->maxstack + 8 > stapel_ende) TRAP(T_STACK);
            if (!tail) { g_rahmen[g_nrahmen].pc = pc; g_rahmen[g_nrahmen].fp = fp; g_rahmen[g_nrahmen].in = in; g_rahmen[g_nrahmen].fk = fk; g_nrahmen++; }
            for (uint32_t i = nps; i < cfk->nslots_lok; i++) nfp[i] = 0;
            fp = nfp; in = cin; fk = cfk; code = fk->code; pc = code; sp = opbase = fp + fk->nslots_lok; MEMLADEN();
            break; }
        case OP_DROP: sp--; break;
        case OP_DROP2: sp -= 2; break;
        case OP_SELECT: { uint32_t c = (uint32_t)sp[-1]; sp -= 2; if (!c) sp[-1] = sp[0]; break; }
        case OP_SELECT2: { uint32_t c = (uint32_t)sp[-1]; sp -= 3; if (!c) { sp[-2] = sp[0]; sp[-1] = sp[1]; } break; }
        case OP_LGET: *sp++ = fp[*pc++]; break;
        case OP_LSET: fp[*pc++] = *--sp; break;
        case OP_LTEE: fp[*pc++] = sp[-1]; break;
        case OP_LGET2: { uint64_t* p = fp + *pc++; sp[0] = p[0]; sp[1] = p[1]; sp += 2; break; }
        case OP_LSET2: { uint64_t* p = fp + *pc++; sp -= 2; p[0] = sp[0]; p[1] = sp[1]; break; }
        case OP_LTEE2: { uint64_t* p = fp + *pc++; p[0] = sp[-2]; p[1] = sp[-1]; break; }
        case OP_GGET: *sp++ = in->glob[*pc++]->v[0]; break;
        case OP_GSET: in->glob[*pc++]->v[0] = *--sp; break;
        case OP_GGET2: { struct wasm_global* g = in->glob[*pc++]; sp[0] = g->v[0]; sp[1] = g->v[1]; sp += 2; break; }
        case OP_GSET2: { struct wasm_global* g = in->glob[*pc++]; sp -= 2; g->v[0] = sp[0]; g->v[1] = sp[1]; break; }
        case OP_TABLE_GET: { struct wasm_tabelle* t = in->tab[*pc++]; uint32_t i = (uint32_t)sp[-1]; if (i >= t->n) TRAP(T_TABELEM); sp[-1] = t->el[i]; break; }
        case OP_TABLE_SET: { struct wasm_tabelle* t = in->tab[*pc++]; uint64_t v = sp[-1]; uint32_t i = (uint32_t)sp[-2]; sp -= 2; if (i >= t->n) TRAP(T_TABELEM); t->el[i] = v; break; }
        case OP_I32_CONST: *sp++ = *pc++; break;
        case OP_I64_CONST: *sp++ = (uint64_t)pc[0] | ((uint64_t)pc[1] << 32); pc += 2; break;
        case OP_REF_NULL: *sp++ = 0; break;
        case OP_REF_IS_NULL: sp[-1] = sp[-1] == 0; break;
        case OP_REF_FUNC: *sp++ = (uint64_t)(uintptr_t)in->funk[*pc++]; break;
        case OP_MEM_INIT: {
            uint32_t di = *pc++; uint32_t n = (uint32_t)sp[-1], s = (uint32_t)sp[-2], d = (uint32_t)sp[-3]; sp -= 3;
            uint32_t dn = in->data_weg[di] ? 0 : in->m->data[di].n;
            if ((uint64_t)s + n > dn || (uint64_t)d + n > msz) TRAP(T_OOB);
            if (n) memcpy(mb + d, in->m->data[di].b + s, n);
            break; }
        case OP_DATA_DROP: in->data_weg[*pc++] = 1; break;
        case OP_MEM_COPY: {
            uint32_t n = (uint32_t)sp[-1], s = (uint32_t)sp[-2], d = (uint32_t)sp[-3]; sp -= 3;
            if ((uint64_t)s + n > msz || (uint64_t)d + n > msz) TRAP(T_OOB);
            if (n) memmove(mb + d, mb + s, n);
            break; }
        case OP_MEM_FILL: {
            uint32_t n = (uint32_t)sp[-1], v = (uint32_t)sp[-2], d = (uint32_t)sp[-3]; sp -= 3;
            if ((uint64_t)d + n > msz) TRAP(T_OOB);
            if (n) memset(mb + d, (int)(v & 0xFF), n);
            break; }
        case OP_TABLE_INIT: {
            uint32_t ei = pc[0], ti = pc[1]; pc += 2;
            uint32_t n = (uint32_t)sp[-1], s = (uint32_t)sp[-2], d = (uint32_t)sp[-3]; sp -= 3;
            struct wasm_tabelle* t = in->tab[ti]; uint32_t en = in->elem_weg[ei] ? 0 : in->m->elem[ei].n;
            if ((uint64_t)s + n > en || (uint64_t)d + n > t->n) TRAP(T_TABELEM);
            for (uint32_t i = 0; i < n; i++) t->el[d + i] = wasm_elem_wert(in, ei, s + i);
            break; }
        case OP_ELEM_DROP: in->elem_weg[*pc++] = 1; break;
        case OP_TABLE_COPY: {
            struct wasm_tabelle* td = in->tab[pc[0]]; struct wasm_tabelle* ts = in->tab[pc[1]]; pc += 2;
            uint32_t n = (uint32_t)sp[-1], s = (uint32_t)sp[-2], d = (uint32_t)sp[-3]; sp -= 3;
            if ((uint64_t)s + n > ts->n || (uint64_t)d + n > td->n) TRAP(T_TABELEM);
            if (n) memmove(td->el + d, ts->el + s, (size_t)n * 8);
            break; }
        case OP_TABLE_GROW: {
            struct wasm_tabelle* t = in->tab[*pc++]; uint32_t n = (uint32_t)sp[-1]; uint64_t v = sp[-2]; sp--;
            int r = wasm_tabelle_wachsen(t, n, v); sp[-1] = (uint32_t)r; break; }
        case OP_TABLE_SIZE: *sp++ = in->tab[*pc++]->n; break;
        case OP_TABLE_FILL: {
            struct wasm_tabelle* t = in->tab[*pc++]; uint32_t n = (uint32_t)sp[-1]; uint64_t v = sp[-2]; uint32_t d = (uint32_t)sp[-3]; sp -= 3;
            if ((uint64_t)d + n > t->n) TRAP(T_TABELEM);
            for (uint32_t i = 0; i < n; i++) t->el[d + i] = v;
            break; }

        /* ── Speicher ── */
#define LD(T, N, CONV) { uint64_t ea = (uint64_t)(uint32_t)sp[-1] + *pc++; if (ea + N > msz) TRAP(T_OOB); T v; memcpy(&v, mb + ea, N); sp[-1] = (CONV); break; }
#define ST(T, N, VAL) { T v = (T)(VAL); uint64_t ea = (uint64_t)(uint32_t)sp[-2] + *pc++; if (ea + N > msz) TRAP(T_OOB); memcpy(mb + ea, &v, N); sp -= 2; break; }
        case 0x28: LD(uint32_t, 4, v)
        case 0x29: LD(uint64_t, 8, v)
        case 0x2A: LD(uint32_t, 4, v)
        case 0x2B: LD(uint64_t, 8, v)
        case 0x2C: LD(int8_t, 1, (uint32_t)(int32_t)v)
        case 0x2D: LD(uint8_t, 1, v)
        case 0x2E: LD(int16_t, 2, (uint32_t)(int32_t)v)
        case 0x2F: LD(uint16_t, 2, v)
        case 0x30: LD(int8_t, 1, (uint64_t)(int64_t)v)
        case 0x31: LD(uint8_t, 1, v)
        case 0x32: LD(int16_t, 2, (uint64_t)(int64_t)v)
        case 0x33: LD(uint16_t, 2, v)
        case 0x34: LD(int32_t, 4, (uint64_t)(int64_t)v)
        case 0x35: LD(uint32_t, 4, v)
        case 0x36: ST(uint32_t, 4, sp[-1])
        case 0x37: ST(uint64_t, 8, sp[-1])
        case 0x38: ST(uint32_t, 4, sp[-1])
        case 0x39: ST(uint64_t, 8, sp[-1])
        case 0x3A: ST(uint8_t, 1, sp[-1])
        case 0x3B: ST(uint16_t, 2, sp[-1])
        case 0x3C: ST(uint8_t, 1, sp[-1])
        case 0x3D: ST(uint16_t, 2, sp[-1])
        case 0x3E: ST(uint32_t, 4, sp[-1])
        case 0x3F: *sp++ = in->mem->seiten; break;
        case 0x40: {
            uint32_t n = (uint32_t)sp[-1];
            int r = wasm_speicher_wachsen(in->mem, n); sp[-1] = (uint32_t)r; MEMLADEN(); break; }

        /* ── Numerik ── */
#define I32A (uint32_t)sp[-2]
#define I32B (uint32_t)sp[-1]
#define BIN32(EXPR) { uint32_t a = I32A, b = I32B; (void)a; (void)b; sp--; sp[-1] = (uint32_t)(EXPR); break; }
#define UN32(EXPR) { uint32_t a = I32B; sp[-1] = (uint32_t)(EXPR); break; }
#define BIN64(EXPR) { uint64_t a = sp[-2], b = sp[-1]; (void)a; (void)b; sp--; sp[-1] = (uint64_t)(EXPR); break; }
#define UN64(EXPR) { uint64_t a = sp[-1]; sp[-1] = (uint64_t)(EXPR); break; }
#define CMP64(EXPR) { uint64_t a = sp[-2], b = sp[-1]; (void)a; (void)b; sp--; sp[-1] = (EXPR) ? 1 : 0; break; }
#define BINF32(EXPR) { float a = f32_von(sp[-2]), b = f32_von(sp[-1]); (void)a; (void)b; sp--; sp[-1] = von_f32(EXPR); break; }
#define CMPF32(EXPR) { float a = f32_von(sp[-2]), b = f32_von(sp[-1]); sp--; sp[-1] = (EXPR) ? 1 : 0; break; }
#define UNF32(EXPR) { float a = f32_von(sp[-1]); sp[-1] = von_f32(EXPR); break; }
#define BINF64(EXPR) { double a = f64_von(sp[-2]), b = f64_von(sp[-1]); (void)a; (void)b; sp--; sp[-1] = von_f64(EXPR); break; }
#define CMPF64(EXPR) { double a = f64_von(sp[-2]), b = f64_von(sp[-1]); sp--; sp[-1] = (EXPR) ? 1 : 0; break; }
#define UNF64(EXPR) { double a = f64_von(sp[-1]); sp[-1] = von_f64(EXPR); break; }
        case 0x45: UN32(a == 0)
        case 0x46: BIN32(a == b)
        case 0x47: BIN32(a != b)
        case 0x48: BIN32((int32_t)a < (int32_t)b)
        case 0x49: BIN32(a < b)
        case 0x4A: BIN32((int32_t)a > (int32_t)b)
        case 0x4B: BIN32(a > b)
        case 0x4C: BIN32((int32_t)a <= (int32_t)b)
        case 0x4D: BIN32(a <= b)
        case 0x4E: BIN32((int32_t)a >= (int32_t)b)
        case 0x4F: BIN32(a >= b)
        case 0x50: { sp[-1] = sp[-1] == 0; break; }
        case 0x51: CMP64(a == b)
        case 0x52: CMP64(a != b)
        case 0x53: CMP64((int64_t)a < (int64_t)b)
        case 0x54: CMP64(a < b)
        case 0x55: CMP64((int64_t)a > (int64_t)b)
        case 0x56: CMP64(a > b)
        case 0x57: CMP64((int64_t)a <= (int64_t)b)
        case 0x58: CMP64(a <= b)
        case 0x59: CMP64((int64_t)a >= (int64_t)b)
        case 0x5A: CMP64(a >= b)
        case 0x5B: CMPF32(a == b)
        case 0x5C: CMPF32(a != b)
        case 0x5D: CMPF32(a < b)
        case 0x5E: CMPF32(a > b)
        case 0x5F: CMPF32(a <= b)
        case 0x60: CMPF32(a >= b)
        case 0x61: CMPF64(a == b)
        case 0x62: CMPF64(a != b)
        case 0x63: CMPF64(a < b)
        case 0x64: CMPF64(a > b)
        case 0x65: CMPF64(a <= b)
        case 0x66: CMPF64(a >= b)
        case 0x67: UN32(clz32(a))
        case 0x68: UN32(ctz32(a))
        case 0x69: UN32(popc32(a))
        case 0x6A: BIN32(a + b)
        case 0x6B: BIN32(a - b)
        case 0x6C: BIN32(a * b)
        case 0x6D: { uint32_t a = I32A, b = I32B; if (!b) TRAP(T_DIV0); if ((int32_t)a == INT32_MIN && (int32_t)b == -1) TRAP(T_OVF); sp--; sp[-1] = (uint32_t)((int32_t)a / (int32_t)b); break; }
        case 0x6E: { uint32_t a = I32A, b = I32B; if (!b) TRAP(T_DIV0); sp--; sp[-1] = a / b; break; }
        case 0x6F: { uint32_t a = I32A, b = I32B; if (!b) TRAP(T_REM0); sp--; sp[-1] = ((int32_t)b == -1) ? 0 : (uint32_t)((int32_t)a % (int32_t)b); break; }
        case 0x70: { uint32_t a = I32A, b = I32B; if (!b) TRAP(T_REM0); sp--; sp[-1] = a % b; break; }
        case 0x71: BIN32(a & b)
        case 0x72: BIN32(a | b)
        case 0x73: BIN32(a ^ b)
        case 0x74: BIN32(a << (b & 31))
        case 0x75: BIN32((int32_t)a >> (b & 31))
        case 0x76: BIN32(a >> (b & 31))
        case 0x77: BIN32(rotl32(a, b))
        case 0x78: BIN32(rotr32(a, b))
        case 0x79: UN64(clz64(a))
        case 0x7A: UN64(ctz64(a))
        case 0x7B: UN64(popc64(a))
        case 0x7C: BIN64(a + b)
        case 0x7D: BIN64(a - b)
        case 0x7E: BIN64(a * b)
        case 0x7F: { uint64_t a = sp[-2], b = sp[-1]; if (!b) TRAP(T_DIV0); if ((int64_t)a == INT64_MIN && (int64_t)b == -1) TRAP(T_OVF); sp--; sp[-1] = (uint64_t)((int64_t)a / (int64_t)b); break; }
        case 0x80: { uint64_t a = sp[-2], b = sp[-1]; if (!b) TRAP(T_DIV0); sp--; sp[-1] = a / b; break; }
        case 0x81: { uint64_t a = sp[-2], b = sp[-1]; if (!b) TRAP(T_REM0); sp--; sp[-1] = ((int64_t)b == -1) ? 0 : (uint64_t)((int64_t)a % (int64_t)b); break; }
        case 0x82: { uint64_t a = sp[-2], b = sp[-1]; if (!b) TRAP(T_REM0); sp--; sp[-1] = a % b; break; }
        case 0x83: BIN64(a & b)
        case 0x84: BIN64(a | b)
        case 0x85: BIN64(a ^ b)
        case 0x86: BIN64(a << (b & 63))
        case 0x87: BIN64((int64_t)a >> (b & 63))
        case 0x88: BIN64(a >> (b & 63))
        case 0x89: BIN64(rotl64(a, b))
        case 0x8A: BIN64(rotr64(a, b))
        case 0x8B: sp[-1] = (uint32_t)sp[-1] & 0x7FFFFFFFu; break;
        case 0x8C: sp[-1] = (uint32_t)sp[-1] ^ 0x80000000u; break;
        case 0x8D: UNF32(f32_ceil(a))
        case 0x8E: UNF32(f32_floor(a))
        case 0x8F: UNF32(f32_trunc(a))
        case 0x90: UNF32(f32_nearest(a))
        case 0x91: UNF32(__builtin_sqrtf(a))
        case 0x92: BINF32(a + b)
        case 0x93: BINF32(a - b)
        case 0x94: BINF32(a * b)
        case 0x95: BINF32(a / b)
        case 0x96: BINF32(f32_min(a, b))
        case 0x97: BINF32(f32_max(a, b))
        case 0x98: { uint32_t a = (uint32_t)sp[-2], b = (uint32_t)sp[-1]; sp--; sp[-1] = (a & 0x7FFFFFFFu) | (b & 0x80000000u); break; }
        case 0x99: sp[-1] &= 0x7FFFFFFFFFFFFFFFull; break;
        case 0x9A: sp[-1] ^= 0x8000000000000000ull; break;
        case 0x9B: UNF64(f64_ceil(a))
        case 0x9C: UNF64(f64_floor(a))
        case 0x9D: UNF64(f64_trunc(a))
        case 0x9E: UNF64(f64_nearest(a))
        case 0x9F: UNF64(__builtin_sqrt(a))
        case 0xA0: BINF64(a + b)
        case 0xA1: BINF64(a - b)
        case 0xA2: BINF64(a * b)
        case 0xA3: BINF64(a / b)
        case 0xA4: BINF64(f64_min(a, b))
        case 0xA5: BINF64(f64_max(a, b))
        case 0xA6: { uint64_t a = sp[-2], b = sp[-1]; sp--; sp[-1] = (a & 0x7FFFFFFFFFFFFFFFull) | (b & 0x8000000000000000ull); break; }
        case 0xA7: sp[-1] = (uint32_t)sp[-1]; break;
        case 0xA8: { double x = (double)f32_von(sp[-1]); if (!(x > -2147483649.0 && x < 2147483648.0)) TRAP(x != x ? T_FLOAT : T_FLOAT); sp[-1] = (uint32_t)(int32_t)x; break; }
        case 0xA9: { double x = (double)f32_von(sp[-1]); if (!(x > -1.0 && x < 4294967296.0)) TRAP(T_FLOAT); sp[-1] = (uint32_t)(int64_t)x; break; }
        case 0xAA: { double x = f64_von(sp[-1]); if (!(x > -2147483649.0 && x < 2147483648.0)) TRAP(T_FLOAT); sp[-1] = (uint32_t)(int32_t)x; break; }
        case 0xAB: { double x = f64_von(sp[-1]); if (!(x > -1.0 && x < 4294967296.0)) TRAP(T_FLOAT); sp[-1] = (uint32_t)(int64_t)x; break; }
        case 0xAC: sp[-1] = (uint64_t)(int64_t)(int32_t)sp[-1]; break;
        case 0xAD: sp[-1] = (uint32_t)sp[-1]; break;
        case 0xAE: { double x = (double)f32_von(sp[-1]); if (!(x >= -9223372036854775808.0 && x < 9223372036854775808.0)) TRAP(T_FLOAT); sp[-1] = (uint64_t)(int64_t)x; break; }
        case 0xAF: { double x = (double)f32_von(sp[-1]); if (!(x > -1.0 && x < 18446744073709551616.0)) TRAP(T_FLOAT); sp[-1] = u64_von_f64(x); break; }
        case 0xB0: { double x = f64_von(sp[-1]); if (!(x >= -9223372036854775808.0 && x < 9223372036854775808.0)) TRAP(T_FLOAT); sp[-1] = (uint64_t)(int64_t)x; break; }
        case 0xB1: { double x = f64_von(sp[-1]); if (!(x > -1.0 && x < 18446744073709551616.0)) TRAP(T_FLOAT); sp[-1] = u64_von_f64(x); break; }
        case 0xB2: sp[-1] = von_f32((float)(int32_t)sp[-1]); break;
        case 0xB3: sp[-1] = von_f32((float)(uint32_t)sp[-1]); break;
        case 0xB4: sp[-1] = von_f32((float)(int64_t)sp[-1]); break;
        case 0xB5: sp[-1] = von_f32((float)(uint64_t)sp[-1]); break;
        case 0xB6: sp[-1] = von_f32((float)f64_von(sp[-1])); break;
        case 0xB7: sp[-1] = von_f64((double)(int32_t)sp[-1]); break;
        case 0xB8: sp[-1] = von_f64((double)(uint32_t)sp[-1]); break;
        case 0xB9: sp[-1] = von_f64((double)(int64_t)sp[-1]); break;
        case 0xBA: sp[-1] = von_f64((double)(uint64_t)sp[-1]); break;
        case 0xBB: sp[-1] = von_f64((double)f32_von(sp[-1])); break;
        case 0xBC: sp[-1] = (uint32_t)sp[-1]; break;
        case 0xBD: break;
        case 0xBE: sp[-1] = (uint32_t)sp[-1]; break;
        case 0xBF: break;
        case 0xC0: sp[-1] = (uint32_t)(int32_t)(int8_t)sp[-1]; break;
        case 0xC1: sp[-1] = (uint32_t)(int32_t)(int16_t)sp[-1]; break;
        case 0xC2: sp[-1] = (uint64_t)(int64_t)(int8_t)sp[-1]; break;
        case 0xC3: sp[-1] = (uint64_t)(int64_t)(int16_t)sp[-1]; break;
        case 0xC4: sp[-1] = (uint64_t)(int64_t)(int32_t)sp[-1]; break;
        case OP_SAT_BASIS + 0: sp[-1] = (uint32_t)sat_i32((double)f32_von(sp[-1])); break;
        case OP_SAT_BASIS + 1: sp[-1] = sat_u32((double)f32_von(sp[-1])); break;
        case OP_SAT_BASIS + 2: sp[-1] = (uint32_t)sat_i32(f64_von(sp[-1])); break;
        case OP_SAT_BASIS + 3: sp[-1] = sat_u32(f64_von(sp[-1])); break;
        case OP_SAT_BASIS + 4: sp[-1] = (uint64_t)sat_i64((double)f32_von(sp[-1])); break;
        case OP_SAT_BASIS + 5: sp[-1] = sat_u64((double)f32_von(sp[-1])); break;
        case OP_SAT_BASIS + 6: sp[-1] = (uint64_t)sat_i64(f64_von(sp[-1])); break;
        case OP_SAT_BASIS + 7: sp[-1] = sat_u64(f64_von(sp[-1])); break;
        default:
            if (op >= OP_SIMD_BASIS && op < OP_SIMD_BASIS + 0x100) {
                const char* tm = 0;
                uint64_t* n = simd_ausfuehren(op - OP_SIMD_BASIS, sp, &pc, mb, msz, &tm);
                if (!n) TRAP(tm ? tm : T_OOB);
                sp = n; break;
            }
            TRAP("internal error: unknown opcode");
        }
        continue;
    fall:
        return 1;
    }
}
