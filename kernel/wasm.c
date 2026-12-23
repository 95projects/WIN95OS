/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * WebAssembly: Decoder und Validierer. Der Validierer uebersetzt jede Funktion nebenbei in einen internen Code aus
 * 32-Bit-Woertern (Spruenge mit aufgeloesten Zielen, Slot-Hoehen und Mitnahmezahlen), den wasm_run.c ausfuehrt.
 *
 * Wertestapel: 64-Bit-Slots; i32/f32 liegen in den unteren 32 Bit, v128 belegt 2 Slots. Die Operandenhoehen im Code sind
 * Slot-Hoehen relativ zum Anfang des Operandenstapels der Funktion (direkt hinter den Lokalen).
 */
#include "wasm.h"
#include "wasm_op.h"
#include <stdlib.h>
#include <string.h>

int (*wasm_abbruch)(void* nutzer) = 0;
void* wasm_abbruch_nutzer = 0;
uint32_t wasm_aufruf_tiefe_max = 12000;

const char* wasm_typ_name(uint8_t t) {
    switch (t) {
    case WT_I32: return "i32"; case WT_I64: return "i64"; case WT_F32: return "f32"; case WT_F64: return "f64";
    case WT_V128: return "v128"; case WT_FUNCREF: return "funcref"; case WT_EXTERNREF: return "externref";
    }
    return "?";
}
static int typ_slots(uint8_t t) { return t == WT_V128 ? 2 : 1; }
static int ist_wert(uint8_t t) { return t == WT_I32 || t == WT_I64 || t == WT_F32 || t == WT_F64 || t == WT_V128 || t == WT_FUNCREF || t == WT_EXTERNREF; }
static int ist_ref(uint8_t t) { return t == WT_FUNCREF || t == WT_EXTERNREF; }
int wasm_typ_gleich(const struct wasm_typ* a, const struct wasm_typ* b) {
    if (a->np != b->np || a->nr != b->nr) return 0;
    if (a->np && memcmp(a->par, b->par, a->np)) return 0;
    if (a->nr && memcmp(a->res, b->res, a->nr)) return 0;
    return 1;
}

/* ───── Lesen ───── */
struct rd { const uint8_t* b; const uint8_t* p; const uint8_t* e; char* fehler; int fmax; int bad; };
static void sets(char* d, int max, const char* s) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static void fehl(struct rd* r, const char* msg) {
    if (r->bad) return;
    r->bad = 1;
    if (!r->fehler || r->fmax < 8) return;
    sets(r->fehler, r->fmax, msg);
    int n = (int)strlen(r->fehler);
    if (n + 12 < r->fmax) {
        uint32_t off = (uint32_t)(r->p - r->b); char t[12]; int k = 0; if (!off) t[k++] = '0'; while (off) { t[k++] = (char)('0' + off % 10); off /= 10; }
        r->fehler[n++] = ' '; r->fehler[n++] = '@'; r->fehler[n++] = '+';
        while (k) r->fehler[n++] = t[--k];
        r->fehler[n] = 0;
    }
}
static uint8_t rd_u8(struct rd* r) { if (r->p >= r->e) { fehl(r, "unexpected end"); return 0; } return *r->p++; }
static uint32_t rd_u32(struct rd* r) {
    uint32_t v = 0; int sh = 0;
    for (;;) {
        if (r->p >= r->e) { fehl(r, "unexpected end"); return 0; }
        uint8_t c = *r->p++;
        if (sh == 28 && (c & 0x70)) { fehl(r, "invalid LEB128 (u32 too large)"); return 0; }
        v |= (uint32_t)(c & 0x7F) << sh;
        if (!(c & 0x80)) return v;
        sh += 7;
        if (sh > 28) { fehl(r, "invalid LEB128 (u32 too long)"); return 0; }
    }
}
static int64_t rd_sn(struct rd* r, int bits) {
    int maxb = (bits + 6) / 7; int64_t v = 0; int sh = 0;
    for (int i = 0; i < maxb; i++) {
        if (r->p >= r->e) { fehl(r, "unexpected end"); return 0; }
        uint8_t c = *r->p++;
        v = (int64_t)((uint64_t)v | ((uint64_t)(c & 0x7F) << sh)); sh += 7;
        if (!(c & 0x80)) {
            if (c & 0x40) v = (int64_t)((uint64_t)v | (~0ull << sh));
            int64_t lo = -((int64_t)1 << (bits - 1)), hi = ((int64_t)1 << (bits - 1)) - 1;
            if (v < lo || v > hi) { fehl(r, "invalid LEB128 (value out of range)"); return 0; }
            return v;
        }
    }
    fehl(r, "invalid LEB128 (too long)"); return 0;
}
static int32_t rd_s32(struct rd* r) { return (int32_t)rd_sn(r, 32); }
static int64_t rd_s33(struct rd* r) { return rd_sn(r, 33); }
static int64_t rd_s64(struct rd* r) {
    /* ein 64-Bit-LEB hat hoechstens 10 Bytes */
    int64_t v = 0; int sh = 0; uint8_t c = 0;
    for (int i = 0; i < 10; i++) {
        if (r->p >= r->e) { fehl(r, "unexpected end"); return 0; }
        c = *r->p++;
        if (i == 9) {
            if ((c & 0x80) || (c != 0x00 && c != 0x7F)) { fehl(r, "invalid LEB128 (s64)"); return 0; }
            v = (int64_t)((uint64_t)v | ((uint64_t)(c & 1) << 63));
            return v;
        }
        v = (int64_t)((uint64_t)v | ((uint64_t)(c & 0x7F) << sh)); sh += 7;
        if (!(c & 0x80)) { if (sh < 64 && (c & 0x40)) v = (int64_t)((uint64_t)v | (~0ull << sh)); return v; }
    }
    fehl(r, "invalid LEB128 (s64)"); return 0;
}
static uint32_t rd_f32bits(struct rd* r) { if (r->e - r->p < 4) { fehl(r, "unexpected end"); return 0; } uint32_t v; memcpy(&v, r->p, 4); r->p += 4; return v; }
static uint64_t rd_f64bits(struct rd* r) { if (r->e - r->p < 8) { fehl(r, "unexpected end"); return 0; } uint64_t v; memcpy(&v, r->p, 8); r->p += 8; return v; }

static int utf8_gueltig(const uint8_t* s, uint32_t n) {
    uint32_t i = 0;
    while (i < n) {
        uint8_t c = s[i];
        if (c < 0x80) { i++; continue; }
        int k; uint32_t cp, min;
        if ((c & 0xE0) == 0xC0) { k = 1; cp = c & 0x1F; min = 0x80; }
        else if ((c & 0xF0) == 0xE0) { k = 2; cp = c & 0x0F; min = 0x800; }
        else if ((c & 0xF8) == 0xF0) { k = 3; cp = c & 0x07; min = 0x10000; }
        else return 0;
        for (int j = 1; j <= k; j++) { if (i + j >= n || (s[i + j] & 0xC0) != 0x80) return 0; cp = (cp << 6) | (s[i + j] & 0x3F); }
        if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return 0;
        i += k + 1;
    }
    return 1;
}
static char* rd_name(struct rd* r) {
    uint32_t n = rd_u32(r); if (r->bad) return 0;
    if ((uint32_t)(r->e - r->p) < n) { fehl(r, "unexpected end (name)"); return 0; }
    if (!utf8_gueltig(r->p, n)) { fehl(r, "malformed UTF-8 encoding"); return 0; }
    char* s = (char*)malloc(n + 1); if (!s) { fehl(r, "out of memory"); return 0; }
    memcpy(s, r->p, n); s[n] = 0; r->p += n; return s;
}
static uint8_t rd_valtype(struct rd* r) { uint8_t t = rd_u8(r); if (!r->bad && !ist_wert(t)) { fehl(r, "invalid value type"); return 0; } return t; }
static uint8_t rd_reftype(struct rd* r) { uint8_t t = rd_u8(r); if (!r->bad && !ist_ref(t)) { fehl(r, "malformed reference type"); return 0; } return t; }

static void* zmalloc(size_t a, size_t b) { if (!a || !b) return calloc(1, 1); return calloc(a, b); }

/* Grenzen */
#define LIM_TYPEN 100000u
#define LIM_FUNKTIONEN 1000000u
#define LIM_PARAM 1000u
#define LIM_LOKALE 50000u
#define LIM_ELEM 10000000u

/* ───── Konstante Ausdruecke (inkl. "extended const": i32/i64 add, sub, mul; global.get auf vorangehende unveraenderliche Globals) ───── */
struct wasm_prog_i { uint8_t op; uint8_t typ; uint64_t a, b; };
struct wasm_prog { uint32_t n; struct wasm_prog_i* i; };
static int rd_ausdr(struct rd* r, struct wasm_modul* m, uint8_t erwartet, struct wasm_ausdr* a, uint32_t nglob_sichtbar) {
    memset(a, 0, sizeof *a);
    struct wasm_prog_i ins[32]; uint32_t n = 0; uint8_t st[32]; uint32_t ns = 0;
    for (;;) {
        uint8_t op = rd_u8(r); if (r->bad) return 0;
        if (op == 0x0B) break;
        if (n >= 32) { fehl(r, "constant expression too long"); return 0; }
        struct wasm_prog_i* x = &ins[n]; memset(x, 0, sizeof *x); x->op = op;
        switch (op) {
        case 0x41: x->a = (uint32_t)rd_s32(r); x->typ = WT_I32; break;
        case 0x42: x->a = (uint64_t)rd_s64(r); x->typ = WT_I64; break;
        case 0x43: x->a = rd_f32bits(r); x->typ = WT_F32; break;
        case 0x44: x->a = rd_f64bits(r); x->typ = WT_F64; break;
        case 0x23: {
            uint32_t g = rd_u32(r); if (r->bad) return 0;
            if (g >= nglob_sichtbar) { fehl(r, "unknown global in constant expression"); return 0; }
            if (m->glob[g].mut) { fehl(r, "constant expression required (mutable global)"); return 0; }
            x->a = g; x->typ = m->glob[g].typ; break; }
        case 0xD0: x->typ = rd_reftype(r); break;
        case 0xD2: {
            uint32_t f = rd_u32(r); if (r->bad) return 0;
            if (f >= m->nfunk) { fehl(r, "unknown function in constant expression"); return 0; }
            m->deklariert[f] = 1; x->a = f; x->typ = WT_FUNCREF; break; }
        case 0xFD: {
            uint32_t sc = rd_u32(r);
            if (sc != 12) { fehl(r, "constant expression required"); return 0; }
            if (r->e - r->p < 16) { fehl(r, "unexpected end"); return 0; }
            memcpy(&x->a, r->p, 8); memcpy(&x->b, r->p + 8, 8); r->p += 16; x->typ = WT_V128; break; }
        case 0x6A: case 0x6B: case 0x6C: case 0x7C: case 0x7D: case 0x7E: {
            uint8_t t = op < 0x70 ? WT_I32 : WT_I64;
            if (ns < 2 || st[ns - 1] != t || st[ns - 2] != t) { fehl(r, "type mismatch in constant expression"); return 0; }
            ns -= 2; x->typ = t; break; }
        default: fehl(r, "constant expression required"); return 0;
        }
        if (ns >= 32) { fehl(r, "constant expression too deep"); return 0; }
        if (op != 0x6A && op != 0x6B && op != 0x6C && op != 0x7C && op != 0x7D && op != 0x7E) st[ns++] = x->typ; else st[ns++] = x->typ;
        n++;
    }
    if (n == 0 || ns != 1 || st[0] != erwartet) { fehl(r, n == 0 || ns != 1 ? "type mismatch in constant expression (stack height)" : "type mismatch in constant expression"); return 0; }
    a->typ = erwartet;
    if (n == 1) {
        struct wasm_prog_i* x = &ins[0];
        switch (x->op) {
        case 0x41: a->art = 0; a->v = x->a; return 1;
        case 0x42: a->art = 1; a->v = x->a; return 1;
        case 0x43: a->art = 2; a->v = x->a; return 1;
        case 0x44: a->art = 3; a->v = x->a; return 1;
        case 0x23: a->art = 4; a->v = x->a; return 1;
        case 0xD0: a->art = 5; return 1;
        case 0xD2: a->art = 6; a->v = x->a; return 1;
        case 0xFD: a->art = 7; a->v = x->a; a->v2 = x->b; return 1;
        }
    }
    struct wasm_prog* p = (struct wasm_prog*)malloc(sizeof *p);
    if (!p) { fehl(r, "out of memory"); return 0; }
    p->i = (struct wasm_prog_i*)malloc(n * sizeof(struct wasm_prog_i));
    if (!p->i) { free(p); fehl(r, "out of memory"); return 0; }
    memcpy(p->i, ins, n * sizeof(struct wasm_prog_i)); p->n = n;
    a->art = 8; a->v = (uint64_t)(uintptr_t)p;
    return 1;
}

static void limits_lesen(struct rd* r, uint32_t grenze, uint32_t* mn, uint32_t* mx, uint8_t* hat_max, int speicher) {
    uint8_t f = rd_u8(r); if (r->bad) return;
    if (f > 1) { fehl(r, speicher && (f == 2 || f == 3) ? "shared memory is not supported" : "invalid limits flags"); return; }
    *mn = rd_u32(r); *hat_max = f & 1; *mx = 0;
    if (f & 1) *mx = rd_u32(r);
    if (r->bad) return;
    if (*mn > grenze) { fehl(r, speicher ? "memory size must be at most 65536 pages (4GiB)" : "table size too large"); return; }
    if ((f & 1) && *mx > grenze) { fehl(r, speicher ? "memory size must be at most 65536 pages (4GiB)" : "table size too large"); return; }
    if ((f & 1) && *mx < *mn) { fehl(r, "size minimum must not be greater than maximum"); return; }
}

/* ───── Funktionskoerper: Validierer + Uebersetzer ───── */
#define NONE 0xFFFFFFFFu
struct ctl {
    uint8_t op;                          /* 0x02 block, 0x03 loop, 0x04 if, 0x05 else, 0x00 Funktion */
    uint32_t np, nr; const uint8_t *par, *res;
    uint32_t th, sh;                     /* Typhoehe und Slot-Hoehe bei Eintritt (ohne Parameter) */
    uint8_t unreach, emitoff;
    uint32_t loop_pc, patch, else_patch;
    uint8_t res1[1];
};
struct fc {
    struct rd* r; struct wasm_modul* m;
    uint8_t* ts; uint32_t nts, capts;
    struct ctl* ctl; uint32_t nctl, capctl;
    uint32_t* code; uint32_t ncode, capcode;
    uint32_t sh, maxsh;
    uint8_t* loktyp; uint32_t* lokslot; uint32_t nlok;
    const struct wasm_typ* ft;
    int bad;
};
static void fc_fehl(struct fc* c, const char* msg) { if (!c->bad) { c->bad = 1; fehl(c->r, msg); } }
static int dead(struct fc* c) { return c->nctl && (c->ctl[c->nctl - 1].unreach || c->ctl[c->nctl - 1].emitoff); }

static uint32_t emit(struct fc* c, uint32_t w) {
    if (dead(c)) return NONE;
    if (c->ncode + 8 > c->capcode) {
        uint32_t nc = c->capcode ? c->capcode * 2 : 256; uint32_t* nb = (uint32_t*)realloc(c->code, nc * 4);
        if (!nb) { fc_fehl(c, "out of memory"); return NONE; }
        c->code = nb; c->capcode = nc;
    }
    c->code[c->ncode] = w; return c->ncode++;
}
static void emit64(struct fc* c, uint64_t v) { emit(c, (uint32_t)v); emit(c, (uint32_t)(v >> 32)); }

static void push(struct fc* c, uint8_t t) {
    if (c->nts >= c->capts) {
        uint32_t nc = c->capts ? c->capts * 2 : 64; uint8_t* nb = (uint8_t*)realloc(c->ts, nc);
        if (!nb) { fc_fehl(c, "out of memory"); return; }
        c->ts = nb; c->capts = nc;
    }
    c->ts[c->nts++] = t; c->sh += t ? typ_slots(t) : 0;
    if (c->sh > c->maxsh) c->maxsh = c->sh;
}
/* liefert den Typ (0 = unbekannt) */
static uint8_t pop(struct fc* c, uint8_t want) {
    if (c->bad) return 0;
    struct ctl* k = &c->ctl[c->nctl - 1];
    if (c->nts == k->th) {
        if (k->unreach) return want;
        fc_fehl(c, "type mismatch: not enough operands"); return 0;
    }
    uint8_t t = c->ts[--c->nts];
    if (t) c->sh -= typ_slots(t);
    if (want && t && t != want) { fc_fehl(c, "type mismatch"); return 0; }
    return t ? t : want;
}
static void unreachable_setzen(struct fc* c) {
    struct ctl* k = &c->ctl[c->nctl - 1];
    c->nts = k->th; c->sh = k->sh; k->unreach = 1;
}
static uint32_t slots_von(const uint8_t* t, uint32_t n) { uint32_t s = 0; for (uint32_t i = 0; i < n; i++) s += typ_slots(t[i]); return s; }
static void ctl_push(struct fc* c, uint8_t op, const uint8_t* par, uint32_t np, const uint8_t* res, uint32_t nr) {
    if (c->nctl >= c->capctl) {
        uint32_t nc = c->capctl ? c->capctl * 2 : 16; struct ctl* nb = (struct ctl*)realloc(c->ctl, nc * sizeof(struct ctl));
        if (!nb) { fc_fehl(c, "out of memory"); return; }
        c->ctl = nb; c->capctl = nc;
    }
    struct ctl* k = &c->ctl[c->nctl++]; memset(k, 0, sizeof *k);
    k->op = op; k->par = par; k->np = np; k->res = res; k->nr = nr;
    k->th = c->nts; k->sh = c->sh;
    k->loop_pc = NONE; k->patch = NONE; k->else_patch = NONE;
    if (c->nctl >= 2) k->emitoff = c->ctl[c->nctl - 2].unreach || c->ctl[c->nctl - 2].emitoff;
}
static void patch_kette(struct fc* c, uint32_t kopf, uint32_t ziel) {
    while (kopf != NONE) { uint32_t n = c->code[kopf]; c->code[kopf] = ziel; kopf = n; }
}
static void emit_ziel(struct fc* c, uint32_t tiefe) {
    if (tiefe >= c->nctl) { fc_fehl(c, "unknown label"); return; }
    struct ctl* k = &c->ctl[c->nctl - 1 - tiefe];
    const uint8_t* ty = k->op == 0x03 ? k->par : k->res; uint32_t n = k->op == 0x03 ? k->np : k->nr;
    uint32_t keep = slots_von(ty, n);
    if (k->op == 0x03) { emit(c, k->loop_pc); }
    else { uint32_t i = emit(c, k->patch); if (i != NONE) k->patch = i; }
    emit(c, keep); emit(c, k->sh);
}
/* Ziel-Typen eines Labels (fuer br_if/br_table-Pruefung) */
static void label_typen(struct fc* c, uint32_t tiefe, const uint8_t** ty, uint32_t* n) {
    struct ctl* k = &c->ctl[c->nctl - 1 - tiefe];
    if (k->op == 0x03) { *ty = k->par; *n = k->np; } else { *ty = k->res; *n = k->nr; }
}
static void pop_typen(struct fc* c, const uint8_t* ty, uint32_t n) { for (uint32_t i = n; i > 0; i--) pop(c, ty[i - 1]); }
static void push_typen(struct fc* c, const uint8_t* ty, uint32_t n) { for (uint32_t i = 0; i < n; i++) push(c, ty[i]); }

static int blocktyp(struct fc* c, const uint8_t** par, uint32_t* np, const uint8_t** res, uint32_t* nr, uint8_t* tmp) {
    struct rd* r = c->r;
    if (r->p >= r->e) { fc_fehl(c, "unexpected end"); return 0; }
    uint8_t b = *r->p;
    *par = 0; *np = 0; *res = 0; *nr = 0;
    if (b == 0x40) { r->p++; return 1; }
    if (ist_wert(b)) { r->p++; tmp[0] = b; *res = tmp; *nr = 1; return 1; }
    int64_t idx = rd_s33(r);
    if (r->bad) { c->bad = 1; return 0; }
    if (idx < 0 || (uint64_t)idx >= c->m->ntyp) { fc_fehl(c, "unknown type"); return 0; }
    const struct wasm_typ* t = &c->m->typ[idx];
    *par = t->par; *np = t->np; *res = t->res; *nr = t->nr; return 1;
}

static int memarg(struct fc* c, uint32_t max_align, uint32_t* off) {
    struct rd* r = c->r;
    uint32_t al = rd_u32(r);
    if (r->bad) { c->bad = 1; return 0; }
    if (al >= 64) { fc_fehl(c, "multi-memory is not supported"); return 0; }
    if (al > max_align) { fc_fehl(c, "alignment must not be larger than natural"); return 0; }
    *off = rd_u32(r);
    if (r->bad) c->bad = 1;
    if (c->m->nmem == 0) { fc_fehl(c, "unknown memory 0"); return 0; }
    return !c->bad;
}

#include "wasm_simd_tab.h"

static int numeric(struct fc* c, uint8_t op) {
    uint8_t a = 0, b = 0, o = 0;
    if (op == 0x45) { a = WT_I32; o = WT_I32; }
    else if (op >= 0x46 && op <= 0x4F) { a = b = WT_I32; o = WT_I32; }
    else if (op == 0x50) { a = WT_I64; o = WT_I32; }
    else if (op >= 0x51 && op <= 0x5A) { a = b = WT_I64; o = WT_I32; }
    else if (op >= 0x5B && op <= 0x60) { a = b = WT_F32; o = WT_I32; }
    else if (op >= 0x61 && op <= 0x66) { a = b = WT_F64; o = WT_I32; }
    else if (op >= 0x67 && op <= 0x69) { a = WT_I32; o = WT_I32; }
    else if (op >= 0x6A && op <= 0x78) { a = b = WT_I32; o = WT_I32; }
    else if (op >= 0x79 && op <= 0x7B) { a = WT_I64; o = WT_I64; }
    else if (op >= 0x7C && op <= 0x8A) { a = b = WT_I64; o = WT_I64; }
    else if (op >= 0x8B && op <= 0x91) { a = WT_F32; o = WT_F32; }
    else if (op >= 0x92 && op <= 0x98) { a = b = WT_F32; o = WT_F32; }
    else if (op >= 0x99 && op <= 0x9F) { a = WT_F64; o = WT_F64; }
    else if (op >= 0xA0 && op <= 0xA6) { a = b = WT_F64; o = WT_F64; }
    else switch (op) {
    case 0xA7: a = WT_I64; o = WT_I32; break;
    case 0xA8: case 0xA9: a = WT_F32; o = WT_I32; break;
    case 0xAA: case 0xAB: a = WT_F64; o = WT_I32; break;
    case 0xAC: case 0xAD: a = WT_I32; o = WT_I64; break;
    case 0xAE: case 0xAF: a = WT_F32; o = WT_I64; break;
    case 0xB0: case 0xB1: a = WT_F64; o = WT_I64; break;
    case 0xB2: case 0xB3: a = WT_I32; o = WT_F32; break;
    case 0xB4: case 0xB5: a = WT_I64; o = WT_F32; break;
    case 0xB6: a = WT_F64; o = WT_F32; break;
    case 0xB7: case 0xB8: a = WT_I32; o = WT_F64; break;
    case 0xB9: case 0xBA: a = WT_I64; o = WT_F64; break;
    case 0xBB: a = WT_F32; o = WT_F64; break;
    case 0xBC: a = WT_F32; o = WT_I32; break;
    case 0xBD: a = WT_F64; o = WT_I64; break;
    case 0xBE: a = WT_I32; o = WT_F32; break;
    case 0xBF: a = WT_I64; o = WT_F64; break;
    case 0xC0: case 0xC1: a = WT_I32; o = WT_I32; break;
    case 0xC2: case 0xC3: case 0xC4: a = WT_I64; o = WT_I64; break;
    default: return 0;
    }
    if (b) pop(c, b);
    pop(c, a); push(c, o);
    emit(c, op);
    return 1;
}

static int koerper(struct fc* c, struct wasm_funk* f, uint32_t fidx_abs) {
    struct rd* r = c->r; struct wasm_modul* m = c->m;
    (void)fidx_abs;
    const struct wasm_typ* ft = &m->typ[f->typ];
    c->ft = ft;
    /* Lokale */
    uint32_t ndecl = rd_u32(r); if (r->bad) return 0;
    uint64_t total = ft->np; uint32_t slot = 0;
    uint32_t cap = ft->np;
    uint8_t* lt = (uint8_t*)malloc(ft->np + 1); uint32_t* ls = (uint32_t*)malloc((ft->np + 1) * 4);
    if (!lt || !ls) { fehl(r, "out of memory"); free(lt); free(ls); return 0; }
    for (uint32_t i = 0; i < ft->np; i++) { lt[i] = ft->par[i]; ls[i] = slot; slot += typ_slots(ft->par[i]); }
    for (uint32_t d = 0; d < ndecl && !r->bad; d++) {
        uint32_t n = rd_u32(r); uint8_t t = rd_valtype(r); if (r->bad) break;
        total += n;
        if (total > LIM_LOKALE) { fehl(r, "too many locals"); break; }
        if (total > cap) {
            cap = (uint32_t)total + 8;
            uint8_t* a = (uint8_t*)realloc(lt, cap); uint32_t* b = (uint32_t*)realloc(ls, cap * 4);
            if (!a || !b) { fehl(r, "out of memory"); if (a) lt = a; if (b) ls = b; break; }
            lt = a; ls = b;
        }
        for (uint32_t i = 0; i < n; i++) { uint32_t ix = (uint32_t)(total - n) + i; lt[ix] = t; ls[ix] = slot; slot += typ_slots(t); }
    }
    if (r->bad) { free(lt); free(ls); return 0; }
    c->loktyp = lt; c->lokslot = ls; c->nlok = (uint32_t)total;
    f->nslots_lok = slot; f->nlok_decl = (uint32_t)total - ft->np;
    f->pslots = slots_von(ft->par, ft->np); f->rslots = slots_von(ft->res, ft->nr);

    c->nts = 0; c->sh = 0; c->maxsh = 0; c->nctl = 0; c->ncode = 0;
    ctl_push(c, 0x00, ft->par, 0, ft->res, ft->nr);

    while (!c->bad && !r->bad) {
        if (r->p >= r->e) { fc_fehl(c, "unexpected end of function body"); break; }
        uint8_t op = rd_u8(r);
        if (r->bad) break;
        switch (op) {
        case 0x00: emit(c, OP_UNREACHABLE); unreachable_setzen(c); break;
        case 0x01: break;
        case 0x02: case 0x03: {
            const uint8_t *par, *res; uint32_t np, nr; uint8_t tmp[1];
            if (!blocktyp(c, &par, &np, &res, &nr, tmp)) break;
            /* tmp lebt nur in dieser Aktivierung: Einzelergebnis in den Kontrollrahmen kopieren */
            pop_typen(c, par, np);
            ctl_push(c, op, par, np, res, nr);
            if (c->bad) break;
            struct ctl* k = &c->ctl[c->nctl - 1];
            if (nr == 1 && res == tmp) { k->res1[0] = tmp[0]; k->res = k->res1; }
            if (op == 0x03) k->loop_pc = dead(c) ? NONE : c->ncode;
            push_typen(c, par, np);
            break; }
        case 0x04: {
            const uint8_t *par, *res; uint32_t np, nr; uint8_t tmp[1];
            if (!blocktyp(c, &par, &np, &res, &nr, tmp)) break;
            pop(c, WT_I32);
            pop_typen(c, par, np);
            uint32_t ii = emit(c, OP_IF);            /* parent-Zustand */
            uint32_t ti = emit(c, NONE);
            (void)ii;
            ctl_push(c, 0x04, par, np, res, nr);
            if (c->bad) break;
            struct ctl* k = &c->ctl[c->nctl - 1];
            if (nr == 1 && res == tmp) { k->res1[0] = tmp[0]; k->res = k->res1; }
            k->else_patch = ti;
            push_typen(c, par, np);
            break; }
        case 0x05: {
            struct ctl* k = &c->ctl[c->nctl - 1];
            if (c->nctl < 2 || k->op != 0x04) { fc_fehl(c, "else without matching if"); break; }
            pop_typen(c, k->res, k->nr);
            if (c->nts != k->th) { fc_fehl(c, "type mismatch: values remaining on stack at else"); break; }
            /* Sprung ans Ende des then-Zweigs */
            uint32_t j = emit(c, OP_JMP); uint32_t t = emit(c, k->patch); if (t != NONE) k->patch = t; (void)j;
            if (k->else_patch != NONE) c->code[k->else_patch] = c->ncode;
            k->else_patch = NONE; k->op = 0x05;
            k->unreach = 0; c->nts = k->th; c->sh = k->sh;
            push_typen(c, k->par, k->np);
            break; }
        case 0x0B: {
            struct ctl* k = &c->ctl[c->nctl - 1];
            pop_typen(c, k->res, k->nr);
            if (c->bad) break;
            if (c->nts != k->th) { fc_fehl(c, "type mismatch: values remaining on stack at end"); break; }
            if (k->op == 0x04) {                       /* if ohne else: Parameter muessen den Ergebnissen entsprechen */
                if (k->np != k->nr || (k->np && memcmp(k->par, k->res, k->np))) { fc_fehl(c, "type mismatch: if without else"); break; }
                if (k->else_patch != NONE) c->code[k->else_patch] = c->ncode;
            }
            patch_kette(c, k->patch, c->ncode);
            if (c->nctl == 1) {                        /* Funktionsende: RETURN immer, Spruenge zeigen darauf */
                k->unreach = 0; k->emitoff = 0; emit(c, OP_RETURN);
                c->nctl = 0;
                goto fertig;
            }
            uint8_t parent_dead = c->ctl[c->nctl - 2].unreach;
            c->nctl--;
            k = &c->ctl[c->nctl];                      /* nur Daten lesen */
            /* Stapel: Ergebnisse oben auf die Blockbasis legen */
            c->nts = k->th; c->sh = k->sh;
            for (uint32_t i = 0; i < k->nr; i++) push(c, k->res[i]);
            (void)parent_dead;
            break; }
        case 0x0C: {
            uint32_t d = rd_u32(r); if (r->bad) break;
            if (d >= c->nctl) { fc_fehl(c, "unknown label"); break; }
            const uint8_t* ty; uint32_t n; label_typen(c, d, &ty, &n);
            pop_typen(c, ty, n);
            emit(c, OP_BR); emit_ziel(c, d);
            unreachable_setzen(c); break; }
        case 0x0D: {
            uint32_t d = rd_u32(r); if (r->bad) break;
            if (d >= c->nctl) { fc_fehl(c, "unknown label"); break; }
            pop(c, WT_I32);
            const uint8_t* ty; uint32_t n; label_typen(c, d, &ty, &n);
            pop_typen(c, ty, n);
            emit(c, OP_BR_IF); emit_ziel(c, d);
            push_typen(c, ty, n); break; }
        case 0x0E: {
            uint32_t n = rd_u32(r); if (r->bad) break;
            if (n > 1000000u || (uint32_t)(r->e - r->p) < n) { fc_fehl(c, "br_table too large"); break; }
            uint32_t* tg = (uint32_t*)malloc((n + 1) * 4); if (!tg) { fc_fehl(c, "out of memory"); break; }
            for (uint32_t i = 0; i <= n; i++) { tg[i] = rd_u32(r); }
            if (r->bad) { free(tg); break; }
            pop(c, WT_I32);
            for (uint32_t i = 0; i <= n; i++) if (tg[i] >= c->nctl) { fc_fehl(c, "unknown label"); break; }
            if (c->bad) { free(tg); break; }
            const uint8_t* dty; uint32_t dn; label_typen(c, tg[n], &dty, &dn);
            for (uint32_t i = 0; i < n && !c->bad; i++) {
                const uint8_t* ty; uint32_t k; label_typen(c, tg[i], &ty, &k);
                if (k != dn) { fc_fehl(c, "type mismatch in br_table"); break; }
                /* Typen pruefen ohne den Stapel zu veraendern (Stapel hier nur lesen) */
                uint32_t saved_nts = c->nts, saved_sh = c->sh;
                pop_typen(c, ty, k);
                c->nts = saved_nts; c->sh = saved_sh;
                if (c->bad) break;
            }
            if (c->bad) { free(tg); break; }
            pop_typen(c, dty, dn);
            emit(c, OP_BR_TABLE); emit(c, n);
            for (uint32_t i = 0; i <= n; i++) emit_ziel(c, tg[i]);
            free(tg);
            unreachable_setzen(c); break; }
        case 0x0F: {
            pop_typen(c, ft->res, ft->nr);
            emit(c, OP_RETURN);
            unreachable_setzen(c); break; }
        case 0x10: {
            uint32_t fi = rd_u32(r); if (r->bad) break;
            if (fi >= m->nfunk) { fc_fehl(c, "unknown function"); break; }
            const struct wasm_typ* t = &m->typ[m->funk_typ[fi]];
            pop_typen(c, t->par, t->np);
            emit(c, OP_CALL); emit(c, fi);
            push_typen(c, t->res, t->nr); break; }
        case 0x11: {
            uint32_t ti = rd_u32(r); uint32_t tb = rd_u32(r); if (r->bad) break;
            if (ti >= m->ntyp) { fc_fehl(c, "unknown type"); break; }
            if (tb >= m->ntab) { fc_fehl(c, "unknown table"); break; }
            if (m->tab[tb].etyp != WT_FUNCREF) { fc_fehl(c, "call_indirect table must be funcref"); break; }
            const struct wasm_typ* t = &m->typ[ti];
            pop(c, WT_I32);
            pop_typen(c, t->par, t->np);
            emit(c, OP_CALL_INDIRECT); emit(c, ti); emit(c, tb);
            push_typen(c, t->res, t->nr); break; }
        case 0x12: {
            uint32_t fi = rd_u32(r); if (r->bad) break;
            if (fi >= m->nfunk) { fc_fehl(c, "unknown function"); break; }
            const struct wasm_typ* t = &m->typ[m->funk_typ[fi]];
            if (t->nr != ft->nr || (t->nr && memcmp(t->res, ft->res, t->nr))) { fc_fehl(c, "type mismatch: return_call results differ from the function's"); break; }
            pop_typen(c, t->par, t->np);
            emit(c, OP_RETURN_CALL); emit(c, fi);
            unreachable_setzen(c); break; }
        case 0x13: {
            uint32_t ti = rd_u32(r); uint32_t tb = rd_u32(r); if (r->bad) break;
            if (ti >= m->ntyp) { fc_fehl(c, "unknown type"); break; }
            if (tb >= m->ntab) { fc_fehl(c, "unknown table"); break; }
            if (m->tab[tb].etyp != WT_FUNCREF) { fc_fehl(c, "return_call_indirect table must be funcref"); break; }
            const struct wasm_typ* t = &m->typ[ti];
            if (t->nr != ft->nr || (t->nr && memcmp(t->res, ft->res, t->nr))) { fc_fehl(c, "type mismatch: return_call_indirect results differ from the function's"); break; }
            pop(c, WT_I32);
            pop_typen(c, t->par, t->np);
            emit(c, OP_RETURN_CALL_INDIRECT); emit(c, ti); emit(c, tb);
            unreachable_setzen(c); break; }
        case 0x1A: {
            uint8_t t = pop(c, 0);
            emit(c, t == WT_V128 ? OP_DROP2 : OP_DROP); break; }
        case 0x1B: {
            pop(c, WT_I32);
            uint8_t t1 = pop(c, 0), t2 = pop(c, t1);
            if (!c->bad && ((t1 && ist_ref(t1)) || (t2 && ist_ref(t2)))) { fc_fehl(c, "select without type needs numeric operands"); break; }
            uint8_t t = t1 ? t1 : t2;
            push(c, t);
            emit(c, t == WT_V128 ? OP_SELECT2 : OP_SELECT); break; }
        case 0x1C: {
            uint32_t n = rd_u32(r); if (r->bad) break;
            if (n != 1) { fc_fehl(c, "invalid result arity"); break; }
            uint8_t t = rd_valtype(r); if (r->bad) break;
            pop(c, WT_I32); pop(c, t); pop(c, t); push(c, t);
            emit(c, t == WT_V128 ? OP_SELECT2 : OP_SELECT); break; }
        case 0x20: case 0x21: case 0x22: {
            uint32_t li = rd_u32(r); if (r->bad) break;
            if (li >= c->nlok) { fc_fehl(c, "unknown local"); break; }
            uint8_t t = c->loktyp[li]; int v2 = t == WT_V128;
            if (op == 0x20) { push(c, t); emit(c, v2 ? OP_LGET2 : OP_LGET); }
            else if (op == 0x21) { pop(c, t); emit(c, v2 ? OP_LSET2 : OP_LSET); }
            else { pop(c, t); push(c, t); emit(c, v2 ? OP_LTEE2 : OP_LTEE); }
            emit(c, c->lokslot[li]); break; }
        case 0x23: case 0x24: {
            uint32_t gi = rd_u32(r); if (r->bad) break;
            if (gi >= m->nglob) { fc_fehl(c, "unknown global"); break; }
            uint8_t t = m->glob[gi].typ; int v2 = t == WT_V128;
            if (op == 0x23) { push(c, t); emit(c, v2 ? OP_GGET2 : OP_GGET); }
            else { if (!m->glob[gi].mut) { fc_fehl(c, "global is immutable"); break; } pop(c, t); emit(c, v2 ? OP_GSET2 : OP_GSET); }
            emit(c, gi); break; }
        case 0x25: case 0x26: {
            uint32_t ti = rd_u32(r); if (r->bad) break;
            if (ti >= m->ntab) { fc_fehl(c, "unknown table"); break; }
            uint8_t et = m->tab[ti].etyp;
            if (op == 0x25) { pop(c, WT_I32); push(c, et); emit(c, OP_TABLE_GET); }
            else { pop(c, et); pop(c, WT_I32); emit(c, OP_TABLE_SET); }
            emit(c, ti); break; }
        case 0x28: case 0x29: case 0x2A: case 0x2B: case 0x2C: case 0x2D: case 0x2E: case 0x2F:
        case 0x30: case 0x31: case 0x32: case 0x33: case 0x34: case 0x35: {
            static const uint8_t lt2[] = { WT_I32, WT_I64, WT_F32, WT_F64, WT_I32, WT_I32, WT_I32, WT_I32, WT_I64, WT_I64, WT_I64, WT_I64, WT_I64, WT_I64 };
            static const uint8_t la[] = { 2, 3, 2, 3, 0, 0, 1, 1, 0, 0, 1, 1, 2, 2 };
            uint32_t off; if (!memarg(c, la[op - 0x28], &off)) break;
            pop(c, WT_I32); push(c, lt2[op - 0x28]);
            emit(c, op); emit(c, off); break; }
        case 0x36: case 0x37: case 0x38: case 0x39: case 0x3A: case 0x3B: case 0x3C: case 0x3D: case 0x3E: {
            static const uint8_t st2[] = { WT_I32, WT_I64, WT_F32, WT_F64, WT_I32, WT_I32, WT_I64, WT_I64, WT_I64 };
            static const uint8_t sa[] = { 2, 3, 2, 3, 0, 1, 0, 1, 2 };
            uint32_t off; if (!memarg(c, sa[op - 0x36], &off)) break;
            pop(c, st2[op - 0x36]); pop(c, WT_I32);
            emit(c, op); emit(c, off); break; }
        case 0x3F: case 0x40: {
            uint8_t z = rd_u8(r); if (r->bad) break;
            if (z != 0) { fc_fehl(c, "zero byte expected"); break; }
            if (m->nmem == 0) { fc_fehl(c, "unknown memory 0"); break; }
            if (op == 0x40) pop(c, WT_I32);
            push(c, WT_I32); emit(c, op); break; }
        case 0x41: { int32_t v = rd_s32(r); push(c, WT_I32); emit(c, OP_I32_CONST); emit(c, (uint32_t)v); break; }
        case 0x42: { int64_t v = rd_s64(r); push(c, WT_I64); emit(c, OP_I64_CONST); emit64(c, (uint64_t)v); break; }
        case 0x43: { uint32_t v = rd_f32bits(r); push(c, WT_F32); emit(c, OP_I32_CONST); emit(c, v); break; }
        case 0x44: { uint64_t v = rd_f64bits(r); push(c, WT_F64); emit(c, OP_I64_CONST); emit64(c, v); break; }
        case 0xD0: { uint8_t t = rd_reftype(r); if (r->bad) break; push(c, t); emit(c, OP_REF_NULL); break; }
        case 0xD1: { uint8_t t = pop(c, 0); if (!c->bad && t && !ist_ref(t)) { fc_fehl(c, "ref.is_null needs a reference"); break; } push(c, WT_I32); emit(c, OP_REF_IS_NULL); break; }
        case 0xD2: {
            uint32_t fi = rd_u32(r); if (r->bad) break;
            if (fi >= m->nfunk) { fc_fehl(c, "unknown function"); break; }
            if (!m->deklariert[fi]) { fc_fehl(c, "undeclared function reference"); break; }
            push(c, WT_FUNCREF); emit(c, OP_REF_FUNC); emit(c, fi); break; }
        case 0xFC: {
            uint32_t s = rd_u32(r); if (r->bad) break;
            if (s <= 7) {
                static const uint8_t in[] = { WT_F32, WT_F32, WT_F64, WT_F64, WT_F32, WT_F32, WT_F64, WT_F64 };
                pop(c, in[s]); push(c, s < 4 ? WT_I32 : WT_I64);
                emit(c, OP_SAT_BASIS + s); break;
            }
            switch (s) {
            case 8: { uint32_t di = rd_u32(r); uint8_t z = rd_u8(r); if (r->bad) break;
                if (m->ndata_zaehl < 0) { fc_fehl(c, "data count section required"); break; }
                if (di >= m->ndata_zaehl) { fc_fehl(c, "unknown data segment"); break; }
                if (z != 0 || m->nmem == 0) { fc_fehl(c, "unknown memory 0"); break; }
                pop(c, WT_I32); pop(c, WT_I32); pop(c, WT_I32); emit(c, OP_MEM_INIT); emit(c, di); break; }
            case 9: { uint32_t di = rd_u32(r); if (r->bad) break;
                if (m->ndata_zaehl < 0) { fc_fehl(c, "data count section required"); break; }
                if (di >= m->ndata_zaehl) { fc_fehl(c, "unknown data segment"); break; }
                emit(c, OP_DATA_DROP); emit(c, di); break; }
            case 10: { uint8_t a = rd_u8(r), b = rd_u8(r); if (r->bad) break;
                if (a || b || m->nmem == 0) { fc_fehl(c, "unknown memory 0"); break; }
                pop(c, WT_I32); pop(c, WT_I32); pop(c, WT_I32); emit(c, OP_MEM_COPY); break; }
            case 11: { uint8_t a = rd_u8(r); if (r->bad) break;
                if (a || m->nmem == 0) { fc_fehl(c, "unknown memory 0"); break; }
                pop(c, WT_I32); pop(c, WT_I32); pop(c, WT_I32); emit(c, OP_MEM_FILL); break; }
            case 12: { uint32_t ei = rd_u32(r), ti = rd_u32(r); if (r->bad) break;
                if (ei >= m->nelem) { fc_fehl(c, "unknown elem segment"); break; }
                if (ti >= m->ntab) { fc_fehl(c, "unknown table"); break; }
                if (m->elem[ei].etyp != m->tab[ti].etyp) { fc_fehl(c, "type mismatch: table.init"); break; }
                pop(c, WT_I32); pop(c, WT_I32); pop(c, WT_I32); emit(c, OP_TABLE_INIT); emit(c, ei); emit(c, ti); break; }
            case 13: { uint32_t ei = rd_u32(r); if (r->bad) break;
                if (ei >= m->nelem) { fc_fehl(c, "unknown elem segment"); break; }
                emit(c, OP_ELEM_DROP); emit(c, ei); break; }
            case 14: { uint32_t d = rd_u32(r), sr = rd_u32(r); if (r->bad) break;
                if (d >= m->ntab || sr >= m->ntab) { fc_fehl(c, "unknown table"); break; }
                if (m->tab[d].etyp != m->tab[sr].etyp) { fc_fehl(c, "type mismatch: table.copy"); break; }
                pop(c, WT_I32); pop(c, WT_I32); pop(c, WT_I32); emit(c, OP_TABLE_COPY); emit(c, d); emit(c, sr); break; }
            case 15: { uint32_t ti = rd_u32(r); if (r->bad) break;
                if (ti >= m->ntab) { fc_fehl(c, "unknown table"); break; }
                pop(c, WT_I32); pop(c, m->tab[ti].etyp); push(c, WT_I32); emit(c, OP_TABLE_GROW); emit(c, ti); break; }
            case 16: { uint32_t ti = rd_u32(r); if (r->bad) break;
                if (ti >= m->ntab) { fc_fehl(c, "unknown table"); break; }
                push(c, WT_I32); emit(c, OP_TABLE_SIZE); emit(c, ti); break; }
            case 17: { uint32_t ti = rd_u32(r); if (r->bad) break;
                if (ti >= m->ntab) { fc_fehl(c, "unknown table"); break; }
                pop(c, WT_I32); pop(c, m->tab[ti].etyp); pop(c, WT_I32); emit(c, OP_TABLE_FILL); emit(c, ti); break; }
            default: fc_fehl(c, "invalid opcode (0xfc prefix)");
            }
            break; }
        case 0xFD: {
            uint32_t s = rd_u32(r); if (r->bad) break;
            if (!simd_validieren(c, s)) { if (!c->bad) fc_fehl(c, "invalid SIMD opcode"); }
            break; }
        default:
            if (op >= 0x45 && op <= 0xC4) { if (!numeric(c, op)) fc_fehl(c, "invalid opcode"); break; }
            fc_fehl(c, "invalid opcode");
        }
    }
    return 0;
fertig:
    if (r->p != r->e) { fehl(r, "operators remaining after end of function"); return 0; }
    f->code = c->code; f->ncode = c->ncode; f->maxstack = c->maxsh + 4;
    return !c->bad && !r->bad;
}

/* ───── Modul ───── */
static void ausdr_frei(struct wasm_ausdr* a) { (void)a; }
static void modul_frei(struct wasm_modul* m) {
    if (!m) return;
    for (uint32_t i = 0; i < m->ntyp; i++) free(m->typ[i].par);
    free(m->typ);
    for (uint32_t i = 0; i < m->nimp; i++) { free(m->imp[i].mod); free(m->imp[i].name); }
    free(m->imp); free(m->funk_typ); free(m->tab); free(m->glob);
    for (uint32_t i = 0; i < m->nexp; i++) free(m->exp[i].name);
    free(m->exp);
    for (uint32_t i = 0; i < m->nelem; i++) free(m->elem[i].it);
    free(m->elem);
    for (uint32_t i = 0; i < m->ndata; i++) free(m->data[i].b);
    free(m->data);
    for (uint32_t i = 0; i < m->ncode; i++) free(m->code[i].code);
    free(m->code);
    for (uint32_t i = 0; i < m->ncustom; i++) free(m->custom[i].name);
    free(m->custom); free(m->deklariert); free(m->bytes);
    free(m);
    (void)ausdr_frei;
}

static int vec_n(struct rd* r, uint32_t* n, uint32_t max, uint32_t min_elem_bytes) {
    *n = rd_u32(r); if (r->bad) return 0;
    if (*n > max || (min_elem_bytes && (uint64_t)*n * min_elem_bytes > (uint64_t)(r->e - r->p))) { fehl(r, "vector size too large"); return 0; }
    return 1;
}
static int funk_bereit(struct wasm_modul* m, struct rd* r) {
    if (m->deklariert) return 1;
    m->deklariert = (uint8_t*)calloc(m->nfunk ? m->nfunk : 1, 1);
    if (!m->deklariert) { fehl(r, "out of memory"); return 0; }
    return 1;
}

/* Indexraeume mit den Importen vorbelegen (auch wenn der jeweilige Abschnitt fehlt) */
static int raeume_bereit(struct wasm_modul* m, struct rd* r) {
    if (m->deklariert) return 1;
    if (!m->funk_typ) {
        m->nfunk = m->nfunk_imp; m->funk_typ = (uint32_t*)zmalloc(m->nfunk, 4);
        if (!m->funk_typ) { fehl(r, "out of memory"); return 0; }
        uint32_t k = 0; for (uint32_t i = 0; i < m->nimp; i++) if (m->imp[i].art == 0) m->funk_typ[k++] = m->imp[i].typ_idx;
    }
    if (!m->tab) {
        m->ntab = m->ntab_imp; m->tab = (struct wasm_tabtyp*)zmalloc(m->ntab, sizeof(struct wasm_tabtyp));
        if (!m->tab) { fehl(r, "out of memory"); return 0; }
        uint32_t k = 0; for (uint32_t i = 0; i < m->nimp; i++) if (m->imp[i].art == 1) { m->tab[k].etyp = m->imp[i].etyp; m->tab[k].min = m->imp[i].min; m->tab[k].max = m->imp[i].max; m->tab[k].hat_max = m->imp[i].hat_max; k++; }
    }
    if (!m->glob) {
        m->nglob = m->nglob_imp; m->glob = (struct wasm_globtyp*)zmalloc(m->nglob, sizeof(struct wasm_globtyp));
        if (!m->glob) { fehl(r, "out of memory"); return 0; }
        uint32_t k = 0; for (uint32_t i = 0; i < m->nimp; i++) if (m->imp[i].art == 3) { m->glob[k].typ = m->imp[i].gtyp; m->glob[k].mut = m->imp[i].gmut; k++; }
    }
    m->nmem = m->nmem_imp;
    return 1;
}
static const struct { uint8_t id, ord; } ABSCHNITT[] = { {1,1},{2,2},{3,3},{4,4},{5,5},{6,6},{7,7},{8,8},{9,9},{12,10},{10,11},{11,12} };

struct wasm_modul* wasm_laden(const uint8_t* b, uint32_t n, char* fehler, int fmax) {
    struct wasm_modul* m = (struct wasm_modul*)calloc(1, sizeof *m);
    if (!m) { sets(fehler, fmax, "out of memory"); return 0; }
    m->bytes = (uint8_t*)malloc(n ? n : 1);
    if (!m->bytes) { free(m); sets(fehler, fmax, "out of memory"); return 0; }
    memcpy(m->bytes, b, n); m->nbytes = n; m->start = -1; m->ndata_zaehl = -1;
    struct rd R = { m->bytes, m->bytes, m->bytes + n, fehler, fmax, 0 };
    struct rd* r = &R;
    if (fehler && fmax) fehler[0] = 0;
    if (n < 4 || memcmp(r->p, "\0asm", 4)) { fehl(r, "expected magic word 00 61 73 6d"); goto bad; }
    r->p += 4;
    if (n < 8 || r->p[0] != 1 || r->p[1] || r->p[2] || r->p[3]) { fehl(r, "expected version 01 00 00 00"); goto bad; }
    r->p += 4;
    int letzte = 0;
    uint32_t nlokal_funk = 0, ncode_gelesen = 0;
    struct { const uint8_t* p; uint32_t n; } codesec = { 0, 0 };
    while (r->p < r->e && !r->bad) {
        uint8_t id = rd_u8(r); uint32_t sz = rd_u32(r); if (r->bad) break;
        if ((uint32_t)(r->e - r->p) < sz) { fehl(r, "section out of bounds"); break; }
        struct rd S = *r; S.e = r->p + sz;
        struct rd* s = &S;
        r->p += sz;
        if (id == 0) {
            char* nm = rd_name(s); if (s->bad) { r->bad = 1; break; }
            struct wasm_custom* nc = (struct wasm_custom*)realloc(m->custom, (m->ncustom + 1) * sizeof *nc);
            if (!nc) { free(nm); fehl(r, "out of memory"); break; }
            m->custom = nc; nc[m->ncustom].name = nm; nc[m->ncustom].b = s->p; nc[m->ncustom].n = (uint32_t)(s->e - s->p); m->ncustom++;
            continue;
        }
        int ord = 0; for (unsigned i = 0; i < sizeof ABSCHNITT / sizeof ABSCHNITT[0]; i++) if (ABSCHNITT[i].id == id) ord = ABSCHNITT[i].ord;
        if (!ord) { fehl(r, "unknown section code"); break; }
        if (ord <= letzte) { fehl(r, "unexpected section (duplicate or out of order)"); break; }
        letzte = ord;
        if (id >= 3 && !raeume_bereit(m, r)) break;
        if (id >= 4 && !funk_bereit(m, r)) break;
        switch (id) {
        case 1: {
            uint32_t cnt; if (!vec_n(s, &cnt, LIM_TYPEN, 3)) break;
            m->typ = (struct wasm_typ*)zmalloc(cnt, sizeof(struct wasm_typ)); m->ntyp = 0;
            if (!m->typ) { fehl(s, "out of memory"); break; }
            for (uint32_t i = 0; i < cnt && !s->bad; i++) {
                if (rd_u8(s) != 0x60) { if (!s->bad) fehl(s, "invalid function type form"); break; }
                uint32_t np, nr;
                if (!vec_n(s, &np, LIM_PARAM, 1)) break;
                uint8_t* tp = (uint8_t*)malloc(np + 1);
                if (!tp) { fehl(s, "out of memory"); break; }
                for (uint32_t k = 0; k < np; k++) tp[k] = rd_valtype(s);
                if (!vec_n(s, &nr, LIM_PARAM, 1)) { free(tp); break; }
                uint8_t* tr = (uint8_t*)realloc(tp, np + nr + 1);
                if (!tr) { free(tp); fehl(s, "out of memory"); break; }
                for (uint32_t k = 0; k < nr; k++) tr[np + k] = rd_valtype(s);
                m->typ[i].np = np; m->typ[i].nr = nr; m->typ[i].par = tr; m->typ[i].res = tr + np; m->ntyp = i + 1;
            }
            break; }
        case 2: {
            uint32_t cnt; if (!vec_n(s, &cnt, LIM_FUNKTIONEN, 4)) break;
            m->imp = (struct wasm_import*)zmalloc(cnt, sizeof(struct wasm_import)); m->nimp = 0;
            if (!m->imp) { fehl(s, "out of memory"); break; }
            for (uint32_t i = 0; i < cnt && !s->bad; i++) {
                struct wasm_import* im = &m->imp[i]; m->nimp = i + 1;
                im->mod = rd_name(s); im->name = rd_name(s);
                if (s->bad) break;
                im->art = rd_u8(s);
                switch (im->art) {
                case 0: im->typ_idx = rd_u32(s); if (!s->bad && im->typ_idx >= m->ntyp) fehl(s, "unknown type"); m->nfunk_imp++; break;
                case 1: im->etyp = rd_reftype(s); limits_lesen(s, 0xFFFFFFFFu, &im->min, &im->max, &im->hat_max, 0); m->ntab_imp++; break;
                case 2: limits_lesen(s, WASM_MAX_SEITEN * 4u, &im->min, &im->max, &im->hat_max, 1); if (++m->nmem_imp > 1 && !s->bad) fehl(s, "multiple memories are not supported"); break;
                case 3: im->gtyp = rd_valtype(s); im->gmut = rd_u8(s); if (!s->bad && im->gmut > 1) fehl(s, "malformed mutability"); m->nglob_imp++; break;
                default: fehl(s, "malformed import kind");
                }
            }
            break; }
        case 3: {
            uint32_t cnt; if (!vec_n(s, &cnt, LIM_FUNKTIONEN, 1)) break;
            nlokal_funk = cnt; m->nfunk = m->nfunk_imp + cnt;
            { uint32_t* nf = (uint32_t*)realloc(m->funk_typ, (m->nfunk ? m->nfunk : 1) * 4); if (!nf) { fehl(s, "out of memory"); break; } m->funk_typ = nf; }
            for (uint32_t i = 0; i < cnt && !s->bad; i++) {
                uint32_t t = rd_u32(s); if (!s->bad && t >= m->ntyp) fehl(s, "unknown type");
                m->funk_typ[m->nfunk_imp + i] = t;
            }
            break; }
        case 4: {
            uint32_t cnt; if (!vec_n(s, &cnt, 100000u, 2)) break;
            m->ntab = m->ntab_imp + cnt; { struct wasm_tabtyp* nt = (struct wasm_tabtyp*)realloc(m->tab, (m->ntab ? m->ntab : 1) * sizeof(struct wasm_tabtyp)); if (!nt) { fehl(s, "out of memory"); break; } m->tab = nt; memset(m->tab + m->ntab_imp, 0, cnt * sizeof(struct wasm_tabtyp)); }
            for (uint32_t i = 0; i < cnt && !s->bad; i++) {
                struct wasm_tabtyp* t = &m->tab[m->ntab_imp + i];
                t->etyp = rd_reftype(s); limits_lesen(s, 0xFFFFFFFFu, &t->min, &t->max, &t->hat_max, 0);
            }
            break; }
        case 5: {
            uint32_t cnt; if (!vec_n(s, &cnt, 16, 2)) break;
            if (m->nmem_imp + cnt > 1) { fehl(s, "multiple memories are not supported"); break; }
            if (cnt == 1) limits_lesen(s, WASM_MAX_SEITEN * 4u, &m->mem_min, &m->mem_max, &m->mem_hat_max, 1);
            m->nmem = m->nmem_imp + cnt;
            break; }
        case 6: {
            uint32_t cnt; if (!vec_n(s, &cnt, 1000000u, 4)) break;
            m->nglob = m->nglob_imp + cnt; { struct wasm_globtyp* ng = (struct wasm_globtyp*)realloc(m->glob, (m->nglob ? m->nglob : 1) * sizeof(struct wasm_globtyp)); if (!ng) { fehl(s, "out of memory"); break; } m->glob = ng; memset(m->glob + m->nglob_imp, 0, cnt * sizeof(struct wasm_globtyp)); }
            for (uint32_t i = 0; i < cnt && !s->bad; i++) {
                struct wasm_globtyp* g = &m->glob[m->nglob_imp + i];
                g->typ = rd_valtype(s); g->mut = rd_u8(s);
                if (!s->bad && g->mut > 1) { fehl(s, "malformed mutability"); break; }
                rd_ausdr(s, m, g->typ, &g->init, m->nglob_imp + i);
            }
            break; }
        case 7: {
            uint32_t cnt; if (!vec_n(s, &cnt, LIM_FUNKTIONEN, 3)) break;
            m->exp = (struct wasm_export*)zmalloc(cnt, sizeof(struct wasm_export)); m->nexp = 0;
            if (!m->exp) { fehl(s, "out of memory"); break; }
            for (uint32_t i = 0; i < cnt && !s->bad; i++) {
                struct wasm_export* e = &m->exp[i]; m->nexp = i + 1;
                e->name = rd_name(s); e->art = rd_u8(s); e->idx = rd_u32(s);
                if (s->bad) break;
                uint32_t lim = e->art == 0 ? m->nfunk : e->art == 1 ? m->ntab : e->art == 2 ? m->nmem : e->art == 3 ? m->nglob : 0;
                if (e->art > 3) { fehl(s, "malformed export kind"); break; }
                if (e->idx >= lim) { fehl(s, "unknown export index"); break; }
                for (uint32_t k = 0; k < i; k++) if (!strcmp(m->exp[k].name, e->name)) { fehl(s, "duplicate export name"); break; }
                if (e->art == 0 && !s->bad) m->deklariert[e->idx] = 1;
            }
            break; }
        case 8: {
            uint32_t f = rd_u32(s); if (s->bad) break;
            if (f >= m->nfunk) { fehl(s, "unknown function"); break; }
            const struct wasm_typ* t = &m->typ[m->funk_typ[f]];
            if (t->np || t->nr) { fehl(s, "invalid start function (must be [] -> [])"); break; }
            m->start = (int32_t)f; break; }
        case 9: {
            uint32_t cnt; if (!vec_n(s, &cnt, LIM_ELEM, 2)) break;
            m->elem = (struct wasm_elem*)zmalloc(cnt, sizeof(struct wasm_elem)); m->nelem = 0;
            if (!m->elem) { fehl(s, "out of memory"); break; }
            for (uint32_t i = 0; i < cnt && !s->bad; i++) {
                struct wasm_elem* e = &m->elem[i]; m->nelem = i + 1;
                uint32_t fl = rd_u32(s); if (s->bad) break;
                if (fl > 7) { fehl(s, "malformed element segment flags"); break; }
                int passiv_oder_dekl = fl & 1, explizit = fl & 2, ausdr = fl & 4;
                e->modus = passiv_oder_dekl ? (explizit ? 2 : 1) : 0;
                e->tab = 0; e->etyp = WT_FUNCREF;
                if (!passiv_oder_dekl) {
                    if (explizit) e->tab = rd_u32(s);
                    if (s->bad) break;
                    if (e->tab >= m->ntab) { fehl(s, "unknown table"); break; }
                    if (!rd_ausdr(s, m, WT_I32, &e->off, m->nglob)) break;
                }
                if (passiv_oder_dekl || explizit) {
                    if (ausdr) e->etyp = rd_reftype(s);
                    else { if (rd_u8(s) != 0x00 && !s->bad) { fehl(s, "malformed element kind"); break; } }
                }
                if (s->bad) break;
                if (!passiv_oder_dekl && e->etyp != m->tab[e->tab].etyp) { fehl(s, "type mismatch: element segment and table"); break; }
                uint32_t k; if (!vec_n(s, &k, LIM_ELEM, 1)) break;
                e->n = k; e->it = (struct wasm_ausdr*)zmalloc(k, sizeof(struct wasm_ausdr));
                if (!e->it) { fehl(s, "out of memory"); break; }
                for (uint32_t j = 0; j < k && !s->bad; j++) {
                    if (ausdr) rd_ausdr(s, m, e->etyp, &e->it[j], m->nglob);
                    else {
                        uint32_t fi = rd_u32(s); if (s->bad) break;
                        if (fi >= m->nfunk) { fehl(s, "unknown function"); break; }
                        e->it[j].art = 6; e->it[j].typ = WT_FUNCREF; e->it[j].v = fi; m->deklariert[fi] = 1;
                    }
                }
            }
            break; }
        case 12: m->ndata_zaehl = rd_u32(s); break;
        case 10: codesec.p = s->p; codesec.n = (uint32_t)(s->e - s->p); {
            uint32_t cnt; if (!vec_n(s, &cnt, LIM_FUNKTIONEN, 1)) break;
            if (cnt != nlokal_funk) { fehl(s, "function and code section have inconsistent lengths"); break; }
            m->ncode = cnt; m->code = (struct wasm_funk*)zmalloc(cnt, sizeof(struct wasm_funk));
            if (!m->code) { fehl(s, "out of memory"); break; }
            for (uint32_t i = 0; i < cnt && !s->bad; i++) {
                uint32_t sz2 = rd_u32(s); if (s->bad) break;
                if ((uint32_t)(s->e - s->p) < sz2) { fehl(s, "function body out of bounds"); break; }
                m->code[i].typ = m->funk_typ[m->nfunk_imp + i]; m->code[i].roh = s->p; m->code[i].roh_n = sz2;
                s->p += sz2; ncode_gelesen++;
            }
            break; }
        case 11: {
            uint32_t cnt; if (!vec_n(s, &cnt, LIM_ELEM, 2)) break;
            if (m->ndata_zaehl >= 0 && (uint32_t)m->ndata_zaehl != cnt) { fehl(s, "data count and data section have inconsistent lengths"); break; }
            m->data = (struct wasm_data*)zmalloc(cnt, sizeof(struct wasm_data)); m->ndata = 0;
            if (!m->data) { fehl(s, "out of memory"); break; }
            for (uint32_t i = 0; i < cnt && !s->bad; i++) {
                struct wasm_data* d = &m->data[i]; m->ndata = i + 1;
                uint32_t fl = rd_u32(s); if (s->bad) break;
                if (fl > 2) { fehl(s, "malformed data segment flags"); break; }
                d->modus = fl == 1 ? 1 : 0; d->mem = 0;
                if (fl == 2) d->mem = rd_u32(s);
                if (s->bad) break;
                if (d->modus == 0) {
                    if (d->mem != 0 || m->nmem == 0) { fehl(s, "unknown memory"); break; }
                    if (!rd_ausdr(s, m, WT_I32, &d->off, m->nglob)) break;
                }
                uint32_t k = rd_u32(s); if (s->bad) break;
                if ((uint32_t)(s->e - s->p) < k) { fehl(s, "unexpected end (data)"); break; }
                d->n = k; d->b = (uint8_t*)malloc(k ? k : 1);
                if (!d->b) { fehl(s, "out of memory"); break; }
                memcpy(d->b, s->p, k); s->p += k;
            }
            break; }
        }
        if (s->bad) { r->bad = 1; break; }
        if (s->p != s->e) { fehl(s, "section size mismatch"); r->bad = 1; break; }
    }
    (void)codesec;
    if (r->bad) goto bad;
    if (!raeume_bereit(m, r) || (!m->deklariert && !funk_bereit(m, r))) goto bad;
    if (m->nfunk == 0 && m->nfunk_imp == 0) { /* kein Funktionsabschnitt: Typindexraum ist leer */ }
    if (nlokal_funk != ncode_gelesen) { fehl(r, "function and code section have inconsistent lengths"); goto bad; }
    if (m->ndata_zaehl >= 0 && m->ndata == 0 && m->ndata_zaehl != 0) { fehl(r, "data count and data section have inconsistent lengths"); goto bad; }
    if (m->ndata_zaehl > 0 && m->ndata == 0) { fehl(r, "data count and data section have inconsistent lengths"); goto bad; }
    if (m->nmem == 0 && m->nmem_imp == 0) m->nmem = 0;
    /* Funktionskoerper validieren und uebersetzen */
    for (uint32_t i = 0; i < m->ncode; i++) {
        struct rd br = { m->bytes, m->code[i].roh, m->code[i].roh + m->code[i].roh_n, fehler, fmax, 0 };
        struct fc c; memset(&c, 0, sizeof c); c.r = &br; c.m = m;
        int ok = koerper(&c, &m->code[i], m->nfunk_imp + i);
        free(c.ts); free(c.ctl); free(c.loktyp); free(c.lokslot);
        if (!ok || c.bad || br.bad) {
            free(c.code);
            if (fehler && fmax > 8 && fehler[0]) {
                /* Funktionsnummer vorn anfuegen */
                char t[48]; uint32_t v = m->nfunk_imp + i; char z[12]; int k = 0; if (!v) z[k++] = '0'; while (v) { z[k++] = (char)('0' + v % 10); v /= 10; }
                int q = 0; const char* pre = "Compiling function #"; while (*pre) t[q++] = *pre++; while (k) t[q++] = z[--k]; t[q++] = ':'; t[q++] = ' '; t[q] = 0;
                char tmp[256]; sets(tmp, sizeof tmp, fehler);
                sets(fehler, fmax, t); int l = (int)strlen(fehler); sets(fehler + l, fmax - l, tmp);
            }
            else if (fehler && fmax) sets(fehler, fmax, "invalid function body");
            m->code[i].code = 0;
            goto bad;
        }
        m->code[i].roh = 0;
    }
    return m;
bad:
    for (uint32_t i = 0; i < m->ncode; i++) { free(m->code[i].code); m->code[i].code = 0; }
    modul_frei(m);
    return 0;
}
int wasm_pruefen(const uint8_t* b, uint32_t n) {
    char t[160]; struct wasm_modul* m = wasm_laden(b, n, t, sizeof t);
    if (!m) return 0;
    modul_frei(m); return 1;
}

/* ───── Laufzeitobjekte ───── */
struct wasm_funktion* wasm_host_neu(const struct wasm_typ* t, wasm_host_fn fn, void* nutzer) {
    struct wasm_funktion* f = (struct wasm_funktion*)calloc(1, sizeof *f);
    if (!f) return 0;
    f->eigener_typ.np = t->np; f->eigener_typ.nr = t->nr;
    f->eigener_typ.par = (uint8_t*)malloc(t->np + t->nr + 1);
    if (!f->eigener_typ.par) { free(f); return 0; }
    memcpy(f->eigener_typ.par, t->par, t->np); memcpy(f->eigener_typ.par + t->np, t->res, t->nr);
    f->eigener_typ.res = f->eigener_typ.par + t->np;
    f->typ = &f->eigener_typ; f->host = fn; f->nutzer = nutzer;
    return f;
}
void (*wasm_speicher_hook)(struct wasm_speicher* m) = 0;
struct wasm_speicher* wasm_speicher_neu(uint32_t min, uint32_t max, int hat_max, int geteilt) {
    if (min > WASM_MAX_SEITEN) return 0;
    struct wasm_speicher* m = (struct wasm_speicher*)calloc(1, sizeof *m);
    if (!m) return 0;
    size_t sz = (size_t)min * WASM_SEITE;
    m->daten = (uint8_t*)calloc(sz ? sz : 1, 1);
    if (!m->daten) { free(m); return 0; }
    m->seiten = min; m->max = max; m->hat_max = (uint8_t)hat_max; m->geteilt = (uint8_t)geteilt;
    return m;
}
int wasm_speicher_wachsen(struct wasm_speicher* m, uint32_t delta) {
    uint32_t alt = m->seiten;
    uint64_t neu = (uint64_t)alt + delta;
    uint32_t lim = m->hat_max && m->max < WASM_MAX_SEITEN ? m->max : WASM_MAX_SEITEN;
    if (neu > lim) return -1;
    if (delta == 0) { if (wasm_speicher_hook) wasm_speicher_hook(m); return (int)alt; }
    size_t sz = (size_t)neu * WASM_SEITE;
    uint8_t* p = (uint8_t*)realloc(m->daten, sz);
    if (!p) return -1;
    memset(p + (size_t)alt * WASM_SEITE, 0, (size_t)delta * WASM_SEITE);
    m->daten = p; m->seiten = (uint32_t)neu; m->version++;
    if (wasm_speicher_hook) wasm_speicher_hook(m);
    return (int)alt;
}
struct wasm_tabelle* wasm_tabelle_neu(uint8_t etyp, uint32_t min, uint32_t max, int hat_max) {
    if (min > 10000000u) return 0;
    struct wasm_tabelle* t = (struct wasm_tabelle*)calloc(1, sizeof *t);
    if (!t) return 0;
    t->el = (uint64_t*)calloc(min ? min : 1, 8);
    if (!t->el) { free(t); return 0; }
    t->etyp = etyp; t->n = min; t->min = min; t->max = max; t->hat_max = (uint8_t)hat_max;
    return t;
}
int wasm_tabelle_wachsen(struct wasm_tabelle* t, uint32_t delta, uint64_t init) {
    uint32_t alt = t->n; uint64_t neu = (uint64_t)alt + delta;
    uint64_t lim = t->hat_max ? t->max : 10000000u; if (lim > 10000000u) lim = 10000000u;
    if (neu > lim) return -1;
    if (delta) {
        uint64_t* p = (uint64_t*)realloc(t->el, (size_t)neu * 8); if (!p) return -1;
        for (uint32_t i = alt; i < neu; i++) p[i] = init;
        t->el = p; t->n = (uint32_t)neu;
    }
    return (int)alt;
}
struct wasm_global* wasm_global_neu(uint8_t typ, int mut) {
    struct wasm_global* g = (struct wasm_global*)calloc(1, sizeof *g);
    if (!g) return 0;
    g->typ = typ; g->mut = (uint8_t)mut; return g;
}

/* konstanten Ausdruck auswerten */
static void ausdr_wert(struct wasm_inst* in, const struct wasm_ausdr* a, uint64_t* v) {
    v[0] = v[1] = 0;
    switch (a->art) {
    case 0: case 1: case 2: case 3: v[0] = a->v; break;
    case 4: { struct wasm_global* g = in->glob[a->v]; v[0] = g->v[0]; v[1] = g->v[1]; break; }
    case 5: break;
    case 6: v[0] = (uint64_t)(uintptr_t)in->funk[a->v]; break;
    case 7: v[0] = a->v; v[1] = a->v2; break;
    case 8: {
        struct wasm_prog* p = (struct wasm_prog*)(uintptr_t)a->v; uint64_t st[34]; int ns = 0;
        for (uint32_t k = 0; k < p->n; k++) {
            struct wasm_prog_i* x = &p->i[k]; uint64_t y, z;
            switch (x->op) {
            case 0x41: case 0x42: case 0x43: case 0x44: st[ns++] = x->a; break;
            case 0x23: st[ns++] = in->glob[x->a]->v[0]; break;
            case 0xD0: st[ns++] = 0; break;
            case 0xD2: st[ns++] = (uint64_t)(uintptr_t)in->funk[x->a]; break;
            case 0x6A: z = st[--ns]; y = st[--ns]; st[ns++] = (uint32_t)(y + z); break;
            case 0x6B: z = st[--ns]; y = st[--ns]; st[ns++] = (uint32_t)(y - z); break;
            case 0x6C: z = st[--ns]; y = st[--ns]; st[ns++] = (uint32_t)((uint32_t)y * (uint32_t)z); break;
            case 0x7C: z = st[--ns]; y = st[--ns]; st[ns++] = y + z; break;
            case 0x7D: z = st[--ns]; y = st[--ns]; st[ns++] = y - z; break;
            case 0x7E: z = st[--ns]; y = st[--ns]; st[ns++] = y * z; break;
            }
        }
        v[0] = st[0]; break; }
    }
}
uint64_t wasm_elem_wert(struct wasm_inst* in, uint32_t ei, uint32_t i) {
    uint64_t v[2]; ausdr_wert(in, &in->m->elem[ei].it[i], v); return v[0];
}

static void link_fehler(char* f, int fmax, const struct wasm_import* im, const char* was) {
    char t[200]; int n = 0;
    const char* a = "Import #"; while (*a && n < 150) t[n++] = *a++;
    t[n] = 0;
    sets(f, fmax, "LinkError: ");
    int l = (int)strlen(f);
    /* "mod"."name": was */
    if (l + 1 < fmax) f[l++] = '"';
    for (const char* p = im->mod; *p && l + 2 < fmax; p++) f[l++] = *p;
    if (l + 4 < fmax) { f[l++] = '"'; f[l++] = '.'; f[l++] = '"'; }
    for (const char* p = im->name; *p && l + 2 < fmax; p++) f[l++] = *p;
    if (l + 3 < fmax) { f[l++] = '"'; f[l++] = ':'; f[l++] = ' '; }
    f[l] = 0;
    sets(f + l, fmax - l, was);
}

struct wasm_inst* wasm_instanziieren(struct wasm_modul* m, union wasm_binding* imp, char* fehler, int fmax, int* link_fehler_aus) {
    static uint32_t zaehler = 0;
    *link_fehler_aus = 0;
    struct wasm_inst* in = (struct wasm_inst*)calloc(1, sizeof *in);
    if (!in) { sets(fehler, fmax, "out of memory"); return 0; }
    in->m = m; in->id = ++zaehler;
    in->funk = (struct wasm_funktion**)zmalloc(m->nfunk, sizeof(void*));
    in->tab = (struct wasm_tabelle**)zmalloc(m->ntab, sizeof(void*));
    in->glob = (struct wasm_global**)zmalloc(m->nglob, sizeof(void*));
    in->eigene = (struct wasm_funktion*)zmalloc(m->ncode, sizeof(struct wasm_funktion));
    in->elem_weg = (uint8_t*)calloc(m->nelem + 1, 1); in->data_weg = (uint8_t*)calloc(m->ndata + 1, 1);
    if (!in->funk || !in->tab || !in->glob || !in->eigene || !in->elem_weg || !in->data_weg) { sets(fehler, fmax, "out of memory"); return 0; }
    uint32_t fi = 0, ti = 0, gi = 0;
    for (uint32_t i = 0; i < m->nimp; i++) {
        const struct wasm_import* im = &m->imp[i];
        switch (im->art) {
        case 0: {
            struct wasm_funktion* f = imp[i].f;
            if (!f) { link_fehler(fehler, fmax, im, "function import requires a callable"); *link_fehler_aus = 1; return 0; }
            if (!wasm_typ_gleich(f->typ, &m->typ[im->typ_idx])) { link_fehler(fehler, fmax, im, "imported function does not match the expected type"); *link_fehler_aus = 1; return 0; }
            in->funk[fi++] = f; break; }
        case 1: {
            struct wasm_tabelle* t = imp[i].t;
            if (!t) { link_fehler(fehler, fmax, im, "table import requires a WebAssembly.Table"); *link_fehler_aus = 1; return 0; }
            if (t->etyp != im->etyp) { link_fehler(fehler, fmax, im, "imported table does not match the expected type"); *link_fehler_aus = 1; return 0; }
            if (t->n < im->min) { link_fehler(fehler, fmax, im, "table import has fewer elements than required"); *link_fehler_aus = 1; return 0; }
            if (im->hat_max && (!t->hat_max || t->max > im->max)) { link_fehler(fehler, fmax, im, "table import has a larger maximum size than required"); *link_fehler_aus = 1; return 0; }
            in->tab[ti++] = t; break; }
        case 2: {
            struct wasm_speicher* mm = imp[i].m;
            if (!mm) { link_fehler(fehler, fmax, im, "memory import must be a WebAssembly.Memory object"); *link_fehler_aus = 1; return 0; }
            if (mm->seiten < im->min) { link_fehler(fehler, fmax, im, "memory import has fewer pages than required"); *link_fehler_aus = 1; return 0; }
            if (im->hat_max && (!mm->hat_max || mm->max > im->max)) { link_fehler(fehler, fmax, im, "memory import has a larger maximum size than required"); *link_fehler_aus = 1; return 0; }
            in->mem = mm; break; }
        case 3: {
            struct wasm_global* g = imp[i].g;
            if (!g) { link_fehler(fehler, fmax, im, "global import must be a number, valid Wasm reference, or WebAssembly.Global object"); *link_fehler_aus = 1; return 0; }
            if (g->typ != im->gtyp || g->mut != im->gmut) { link_fehler(fehler, fmax, im, "imported global does not match the expected type or mutability"); *link_fehler_aus = 1; return 0; }
            in->glob[gi++] = g; break; }
        }
    }
    for (uint32_t i = 0; i < m->ncode; i++) {
        struct wasm_funktion* f = &in->eigene[i];
        f->inst = in; f->idx = i; f->typ = &m->typ[m->code[i].typ];
        in->funk[m->nfunk_imp + i] = f;
    }
    for (uint32_t i = m->ntab_imp; i < m->ntab; i++) {
        struct wasm_tabelle* t = wasm_tabelle_neu(m->tab[i].etyp, m->tab[i].min, m->tab[i].max, m->tab[i].hat_max);
        if (!t) { sets(fehler, fmax, "out of memory (table)"); return 0; }
        in->tab[i] = t;
    }
    if (m->nmem && !in->mem) {
        in->mem = wasm_speicher_neu(m->mem_min, m->mem_max, m->mem_hat_max, 0);
        if (!in->mem) { sets(fehler, fmax, "out of memory (memory)"); return 0; }
    }
    for (uint32_t i = m->nglob_imp; i < m->nglob; i++) {
        struct wasm_global* g = wasm_global_neu(m->glob[i].typ, m->glob[i].mut);
        if (!g) { sets(fehler, fmax, "out of memory (global)"); return 0; }
        ausdr_wert(in, &m->glob[i].init, g->v);
        in->glob[i] = g;
    }
    /* aktive Segmente: erst Elemente, dann Daten (Reihenfolge der Spezifikation) */
    for (uint32_t i = 0; i < m->nelem; i++) {
        struct wasm_elem* e = &m->elem[i];
        if (e->modus == 0) {
            uint64_t off[2]; ausdr_wert(in, &e->off, off);
            struct wasm_tabelle* t = in->tab[e->tab];
            if ((uint64_t)(uint32_t)off[0] + e->n > t->n) { sets(fehler, fmax, "RuntimeError: table initializer is out of bounds"); return 0; }
            for (uint32_t j = 0; j < e->n; j++) t->el[(uint32_t)off[0] + j] = wasm_elem_wert(in, i, j);
            in->elem_weg[i] = 1;
        } else if (e->modus == 2) in->elem_weg[i] = 1;
    }
    for (uint32_t i = 0; i < m->ndata; i++) {
        struct wasm_data* d = &m->data[i];
        if (d->modus == 0) {
            uint64_t off[2]; ausdr_wert(in, &d->off, off);
            if (!in->mem || (uint64_t)(uint32_t)off[0] + d->n > (uint64_t)in->mem->seiten * WASM_SEITE) { sets(fehler, fmax, "RuntimeError: data segment is out of bounds"); return 0; }
            memcpy(in->mem->daten + (uint32_t)off[0], d->b, d->n);
            in->data_weg[i] = 1;
        }
    }
    if (m->start >= 0) {
        char t[200];
        if (wasm_aufruf(in->funk[m->start], 0, 0, t, sizeof t)) { sets(fehler, fmax, t); return 0; }
    }
    return in;
}
