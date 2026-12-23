/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* vmcpu_exec.h - Befehlsdecodierung und Ausnahmebehandlung zu vmcpu.h (wird von dort eingebunden), 16/32/64 Bit */

#include "vmcpu_pm.h"
#include "vmcpu_fpu.h"

static inline int vm_cond(vm_cpu* c, int cc) {
    uint32_t f = c->eflags; int r;
    switch (cc >> 1) {
    case 0: r = (f & VMF_OF) != 0; break;
    case 1: r = (f & VMF_CF) != 0; break;
    case 2: r = (f & VMF_ZF) != 0; break;
    case 3: r = (f & (VMF_CF | VMF_ZF)) != 0; break;
    case 4: r = (f & VMF_SF) != 0; break;
    case 5: r = (f & VMF_PF) != 0; break;
    case 6: r = ((f & VMF_SF) != 0) != ((f & VMF_OF) != 0); break;
    default: r = (f & VMF_ZF) || (((f & VMF_SF) != 0) != ((f & VMF_OF) != 0)); break;
    }
    return (cc & 1) ? !r : r;
}

/* ---------------------------------------------------------------- Hilfen */
#define RB(c) (((c)->rex & 1) ? 8 : 0)
#define RR(c) (((c)->rex & 4) ? 8 : 0)

/* vorzeichenerweitertes Byte auf Operandengroesse sz */
static inline uint64_t vm_sx8(uint64_t v, int sz) { return (uint64_t)(int64_t)(int8_t)v & MSK(sz); }
/* Direktoperand in Operandengroesse (64 Bit: 32 Bit vorzeichenerweitert) */
static inline uint64_t vm_imm(vm_cpu* c, int sz) {
    if (sz == 1) return FETCH8(c);
    if (sz == 2) return FETCH16(c);
    if (sz == 4) return FETCH32(c);
    return (uint64_t)(int64_t)(int32_t)FETCH32(c);
}
static inline int vm_immlen(int sz) { return sz == 1 ? 1 : sz == 2 ? 2 : 4; }

static inline uint64_t vm_amask(vm_cpu* c) { return c->asz == 8 ? ~0ull : c->asz == 4 ? 0xFFFFFFFFull : 0xFFFFull; }
static inline uint64_t vm_a_get(vm_cpu* c, int n) { return c->r[n] & vm_amask(c); }
static inline void vm_a_set(vm_cpu* c, int n, uint64_t v) {
    if (c->asz == 8) c->r[n] = v;
    else if (c->asz == 4) c->r[n] = (uint32_t)v;
    else c->r[n] = (c->r[n] & ~0xFFFFull) | (v & 0xFFFF);
}
static inline void vm_a_add(vm_cpu* c, int n, int64_t d) { vm_a_set(c, n, vm_a_get(c, n) + (uint64_t)d); }
#define A_CX(c) vm_a_get(c, VM_ECX)
static inline void vm_set_cx(vm_cpu* c, uint64_t v) { vm_a_set(c, VM_ECX, v); }

static uint32_t vm_flags_image(vm_cpu* c) {
    return c->eflags & (0xFFFFu | (c->gen >= 4 ? VMF_AC : 0u) | (c->gen >= 5 ? 0x00200000u : 0u));
}

static void vm_string(vm_cpu* c, int op, int sz) {
    int src_seg = c->segpre >= 0 ? c->segpre : VM_DS;
    int64_t d = (c->eflags & VMF_DF) ? -(int64_t)sz : (int64_t)sz;
    int rep = c->rep;
    int cmpish = (op == 0xA6 || op == 0xA7 || op == 0xAE || op == 0xAF);
    if (rep && A_CX(c) == 0) return;
    for (;;) {
        switch (op) {
        case 0xA4: case 0xA5: { /* MOVS */
            uint64_t v = vm_rd(c, src_seg, vm_a_get(c, VM_ESI), sz);
            vm_wr(c, VM_ES, vm_a_get(c, VM_EDI), v, sz);
            vm_a_add(c, VM_ESI, d); vm_a_add(c, VM_EDI, d); break; }
        case 0xA6: case 0xA7: { /* CMPS */
            uint64_t a = vm_rd(c, src_seg, vm_a_get(c, VM_ESI), sz);
            uint64_t b = vm_rd(c, VM_ES, vm_a_get(c, VM_EDI), sz);
            vm_alu(c, 7, a, b, sz);
            vm_a_add(c, VM_ESI, d); vm_a_add(c, VM_EDI, d); break; }
        case 0xAA: case 0xAB: { /* STOS */
            vm_wr(c, VM_ES, vm_a_get(c, VM_EDI), vm_getreg(c, VM_EAX, sz), sz);
            vm_a_add(c, VM_EDI, d); break; }
        case 0xAC: case 0xAD: { /* LODS */
            uint64_t v = vm_rd(c, src_seg, vm_a_get(c, VM_ESI), sz);
            vm_setreg(c, VM_EAX, v, sz);
            vm_a_add(c, VM_ESI, d); break; }
        case 0xAE: case 0xAF: { /* SCAS */
            uint64_t b = vm_rd(c, VM_ES, vm_a_get(c, VM_EDI), sz);
            vm_alu(c, 7, vm_getreg(c, VM_EAX, sz), b, sz);
            vm_a_add(c, VM_EDI, d); break; }
        case 0x6C: case 0x6D: { /* INS */
            vm_io_chk(c, (uint16_t)c->r[VM_EDX], sz);
            uint32_t v = c->io_r ? c->io_r(c->ctx, (uint16_t)c->r[VM_EDX], sz) : (uint32_t)MSK(sz);
            vm_wr(c, VM_ES, vm_a_get(c, VM_EDI), v, sz);
            vm_a_add(c, VM_EDI, d); break; }
        case 0x6E: case 0x6F: { /* OUTS */
            vm_io_chk(c, (uint16_t)c->r[VM_EDX], sz);
            uint32_t v = (uint32_t)vm_rd(c, src_seg, vm_a_get(c, VM_ESI), sz);
            if (c->io_w) c->io_w(c->ctx, (uint16_t)c->r[VM_EDX], v, sz);
            vm_a_add(c, VM_ESI, d); break; }
        }
        if (!rep) return;
        vm_set_cx(c, A_CX(c) - 1);
        if (A_CX(c) == 0) return;
        if (cmpish) {
            int zf = (c->eflags & VMF_ZF) != 0;
            if (rep == 1 && !zf) return;     /* REPE: Abbruch bei ungleich */
            if (rep == 2 && zf) return;      /* REPNE: Abbruch bei gleich */
        }
    }
}

typedef __int128 vm_i128;

/* 128 durch 64 Bit mit Host-DIV (Voraussetzung: hi < d, sonst Host-Ausnahme) */
static inline void vm_divq(uint64_t hi, uint64_t lo, uint64_t d, uint64_t* q, uint64_t* r) {
    uint64_t qq, rr;
    __asm__ volatile("divq %4" : "=a"(qq), "=d"(rr) : "a"(lo), "d"(hi), "r"(d) : "cc");
    *q = qq; *r = rr;
}
static inline int vm_popcnt64(uint64_t v) { int n = 0; while (v) { v &= v - 1; n++; } return n; }

static void vm_mul_div(vm_cpu* c, int sub, vm_ea* e, int sz) {
    uint32_t f = c->eflags & ~ARITH_FL;
    uint64_t src = vm_ea_get(c, e, sz);
    switch (sub) {
    case 4: { /* MUL */
        if (sz == 1) { uint32_t r = (uint32_t)(c->r[0] & 0xFF) * (uint32_t)src; vm_setreg(c, VM_EAX, r, 2); if (r >> 8) f |= VMF_CF | VMF_OF; }
        else if (sz == 2) { uint32_t r = (uint32_t)(c->r[0] & 0xFFFF) * (uint32_t)src; vm_setreg(c, VM_EAX, r & 0xFFFF, 2); vm_setreg(c, VM_EDX, r >> 16, 2); if (r >> 16) f |= VMF_CF | VMF_OF; }
        else if (sz == 4) { uint64_t r = (uint64_t)(uint32_t)c->r[0] * src; c->r[VM_EAX] = (uint32_t)r; c->r[VM_EDX] = (uint32_t)(r >> 32); if (r >> 32) f |= VMF_CF | VMF_OF; }
        else { vm_u128 r = (vm_u128)c->r[0] * src; c->r[VM_EAX] = (uint64_t)r; c->r[VM_EDX] = (uint64_t)(r >> 64); if (r >> 64) f |= VMF_CF | VMF_OF; }
        break; }
    case 5: { /* IMUL */
        if (sz == 1) { int32_t r = (int32_t)(int8_t)c->r[0] * (int32_t)(int8_t)src; vm_setreg(c, VM_EAX, (uint32_t)r, 2); if (r != (int8_t)r) f |= VMF_CF | VMF_OF; }
        else if (sz == 2) { int32_t r = (int32_t)(int16_t)c->r[0] * (int32_t)(int16_t)src; vm_setreg(c, VM_EAX, (uint32_t)r & 0xFFFF, 2); vm_setreg(c, VM_EDX, (uint32_t)r >> 16, 2); if (r != (int16_t)r) f |= VMF_CF | VMF_OF; }
        else if (sz == 4) { int64_t r = (int64_t)(int32_t)c->r[0] * (int64_t)(int32_t)src; c->r[VM_EAX] = (uint32_t)r; c->r[VM_EDX] = (uint32_t)((uint64_t)r >> 32); if (r != (int64_t)(int32_t)r) f |= VMF_CF | VMF_OF; }
        else { vm_i128 r = (vm_i128)(int64_t)c->r[0] * (vm_i128)(int64_t)src; c->r[VM_EAX] = (uint64_t)r; c->r[VM_EDX] = (uint64_t)((vm_u128)r >> 64); if (r != (vm_i128)(int64_t)r) f |= VMF_CF | VMF_OF; }
        break; }
    case 6: { /* DIV */
        if (src == 0) EXC_DE(c);
        if (sz == 1) { uint32_t n = c->r[0] & 0xFFFF; uint32_t q = n / (uint32_t)src, r = n % (uint32_t)src; if (q > 0xFF) EXC_DE(c); c->r[0] = (c->r[0] & ~0xFFFFull) | ((uint64_t)r << 8) | q; }
        else if (sz == 2) { uint32_t n = ((uint32_t)(c->r[VM_EDX] & 0xFFFF) << 16) | (uint32_t)(c->r[0] & 0xFFFF); uint32_t q = n / (uint32_t)src, r = n % (uint32_t)src; if (q > 0xFFFF) EXC_DE(c); vm_setreg(c, VM_EAX, q, 2); vm_setreg(c, VM_EDX, r, 2); }
        else if (sz == 4) { uint64_t n = ((uint64_t)(uint32_t)c->r[VM_EDX] << 32) | (uint32_t)c->r[0]; uint64_t q = n / src, r = n % src; if (q > 0xFFFFFFFFull) EXC_DE(c); c->r[VM_EAX] = (uint32_t)q; c->r[VM_EDX] = (uint32_t)r; }
        else { if (c->r[VM_EDX] >= src) EXC_DE(c); uint64_t q, r; vm_divq(c->r[VM_EDX], c->r[0], src, &q, &r); c->r[VM_EAX] = q; c->r[VM_EDX] = r; }
        c->eflags = (c->eflags & ~ARITH_FL) | (f & 0); return; }
    default: { /* IDIV */
        if (src == 0) EXC_DE(c);
        if (sz == 1) { int32_t n = (int16_t)(c->r[0] & 0xFFFF), dv = (int8_t)src; if (n == -32768 && dv == -1) EXC_DE(c); int32_t q = n / dv, r = n % dv; if (q > 127 || q < -128) EXC_DE(c); c->r[0] = (c->r[0] & ~0xFFFFull) | ((uint64_t)((uint32_t)r & 0xFF) << 8) | ((uint32_t)q & 0xFF); }
        else if (sz == 2) { int32_t n = (int32_t)(((uint32_t)(c->r[VM_EDX] & 0xFFFF) << 16) | (uint32_t)(c->r[0] & 0xFFFF)), dv = (int16_t)src; if (n == (int32_t)0x80000000 && dv == -1) EXC_DE(c); int32_t q = n / dv, r = n % dv; if (q > 32767 || q < -32768) EXC_DE(c); vm_setreg(c, VM_EAX, (uint32_t)q, 2); vm_setreg(c, VM_EDX, (uint32_t)r, 2); }
        else if (sz == 4) { int64_t n = (int64_t)(((uint64_t)(uint32_t)c->r[VM_EDX] << 32) | (uint32_t)c->r[0]), dv = (int32_t)src; if (n == (int64_t)0x8000000000000000ull && dv == -1) EXC_DE(c); int64_t q = n / dv, r = n % dv; if (q > 2147483647ll || q < -2147483648ll) EXC_DE(c); c->r[VM_EAX] = (uint32_t)q; c->r[VM_EDX] = (uint32_t)r; }
        else {
            uint64_t hi = c->r[VM_EDX], lo = c->r[0], d = src;
            int nn = (int64_t)hi < 0, dn = (int64_t)d < 0;
            if (nn) { lo = ~lo + 1; hi = ~hi + (lo == 0); }
            if (dn) d = ~d + 1;
            if (hi >= d) EXC_DE(c);
            uint64_t q, r; vm_divq(hi, lo, d, &q, &r);
            if (nn ^ dn) { if (q > 0x8000000000000000ull) EXC_DE(c); q = ~q + 1; }
            else if (q > 0x7FFFFFFFFFFFFFFFull) EXC_DE(c);
            if (nn) r = ~r + 1;
            c->r[VM_EAX] = q; c->r[VM_EDX] = r; }
        return; }
    }
    c->eflags = (c->eflags & ~ARITH_FL) | f;
}

/* imul r, r/m, imm  und  0F AF: liefert das abgeschnittene Ergebnis und setzt CF/OF */
static uint64_t vm_imul2(vm_cpu* c, uint64_t a, uint64_t b, int sz) {
    uint64_t res; int ov;
    if (sz == 8) { vm_i128 r = (vm_i128)(int64_t)a * (vm_i128)(int64_t)b; res = (uint64_t)r; ov = r != (vm_i128)(int64_t)res; }
    else {
        int64_t sa = sz == 2 ? (int16_t)a : (int32_t)a, sb = sz == 2 ? (int16_t)b : (int32_t)b;
        int64_t r = sa * sb;
        res = (uint64_t)r & MSK(sz);
        ov = sz == 2 ? (r != (int16_t)r) : (r != (int32_t)r);
    }
    c->eflags = (c->eflags & ~(VMF_CF | VMF_OF)) | (ov ? (VMF_CF | VMF_OF) : 0);
    return res;
}

/* Bit-Befehle: op 0 bt 1 bts 2 btr 3 btc; bit = Bitnummer; bei Register-Bitnummer und Speicher: Adresse verschieben */
static void vm_bitop(vm_cpu* c, int op, vm_ea* e, uint64_t bit, int sz, int regform) {
    uint64_t v; uint64_t pos;
    if (e->ismem && regform) {
        int64_t sb = sz == 2 ? (int64_t)(int16_t)bit : sz == 4 ? (int64_t)(int32_t)bit : (int64_t)bit;
        int sh = sz == 2 ? 4 : sz == 4 ? 5 : 6;
        e->off += (uint64_t)((sb >> sh) * sz);
        if (c->asz == 2) e->off &= 0xFFFF; else if (c->asz == 4) e->off = (uint32_t)e->off;
        pos = (uint64_t)sb & (uint64_t)(sz * 8 - 1);
    } else pos = bit & (uint64_t)(sz * 8 - 1);
    v = vm_ea_get(c, e, sz);
    int b = (int)((v >> pos) & 1);
    c->eflags = (c->eflags & ~VMF_CF) | (b ? VMF_CF : 0);
    switch (op) { case 1: v |= 1ull << pos; break; case 2: v &= ~(1ull << pos); break; case 3: v ^= 1ull << pos; break; default: return; }
    vm_ea_put(c, e, v, sz);
}

static uint64_t vm_shxd(vm_cpu* c, int right, uint64_t dst, uint64_t src, unsigned cnt, int sz) {
    cnt &= (sz == 8) ? 63u : 31u;
    if (cnt == 0) return dst;
    int bits = sz * 8; uint64_t m = MSK(sz);
    uint64_t r, cf; uint32_t f = c->eflags & ~ARITH_FL;
    dst &= m; src &= m;
    if (sz >= 4) {
        if (!right) { r = ((dst << cnt) | (src >> (bits - (int)cnt))) & m; cf = (dst >> (bits - (int)cnt)) & 1; }
        else        { r = ((dst >> cnt) | (src << (bits - (int)cnt))) & m; cf = (dst >> (cnt - 1)) & 1; }
    } else if (!right) {
        uint64_t v = (((uint64_t)dst << 16) | src) << cnt;
        r = (v >> 16) & m; cf = (v >> 32) & 1;
    } else {
        uint64_t v = ((uint64_t)src << 16) | dst;
        cf = (v >> (cnt - 1)) & 1; r = (v >> cnt) & m;
    }
    if (((r ^ dst) >> (bits - 1)) & 1) f |= VMF_OF;
    if (cf) f |= VMF_CF;
    c->eflags = f; vm_szp(c, r, sz);
    return r;
}

static void vm_enter(vm_cpu* c, uint32_t size, uint32_t level, int sz) {
    level &= 31;
    vm_push(c, vm_getreg(c, VM_EBP, sz), sz);
    uint64_t frame = vm_sp(c);
    if (level > 0) {
        uint64_t bp = c->l64 ? c->r[VM_EBP] : c->s[VM_SS].big ? (uint32_t)c->r[VM_EBP] : (c->r[VM_EBP] & 0xFFFF);
        uint64_t wm = c->l64 ? ~0ull : c->s[VM_SS].big ? 0xFFFFFFFFull : 0xFFFFull;
        for (uint32_t i = 1; i < level; i++) {
            bp = (bp - (uint64_t)sz) & wm;
            vm_push(c, vm_rd(c, VM_SS, bp, sz), sz);
        }
        vm_push(c, frame, sz);
    }
    vm_setreg(c, VM_EBP, frame, sz);
    vm_set_sp(c, vm_sp(c) - size);
}

/* Opcodes, die im 64-Bit-Modus nicht existieren */
static inline int vm_inv64(uint8_t op) {
    switch (op) {
    case 0x06: case 0x07: case 0x0E: case 0x16: case 0x17: case 0x1E: case 0x1F: case 0x27: case 0x2F: case 0x37: case 0x3F:
    case 0x60: case 0x61: case 0x62: case 0x82: case 0x9A: case 0xC4: case 0xC5: case 0xCE: case 0xD4: case 0xD5: case 0xD6: case 0xEA:
        return 1;
    default: return 0;
    }
}

static int vm_op0f_ext(vm_cpu* c, uint8_t op, int sz);
static int vm_op0f_sse(vm_cpu* c, uint8_t op, int sz);
static int vm_op0f38(vm_cpu* c, int sz);
static int vm_op0f3a(vm_cpu* c, int sz);

/* Praefix-Bytes (ausserhalb des 64-Bit-Modus): Segment, Operanden-/Adressgroesse, LOCK, REP */
static inline int vm_ist_praefix(uint8_t op) {
    switch (op) { case 0x26: case 0x2E: case 0x36: case 0x3E: case 0x64: case 0x65: case 0x66: case 0x67: case 0xF0: case 0xF2: case 0xF3: return 1; }
    return 0;
}
/* ---------------------------------------------------------------- Befehl ausfuehren */
static void vm_exec(vm_cpu* c) {
    int l64 = c->l64, big = c->s[VM_CS].big;
    c->segpre = -1; c->rep = 0; c->lock = 0; c->rex = 0;
    int o66 = 0, a67 = 0;
    uint8_t op; int npre = 0;
    int sz, dsz, rsz;
    op = FETCH8(c);
    if (__builtin_expect(!l64 && !vm_ist_praefix(op), 1)) {   /* Schnellweg: kein Praefix, kein 64-Bit-Modus */
        c->o66 = 0; sz = dsz = rsz = big ? 4 : 2; c->asz = sz; c->osz32 = big;
        goto fertig_deko;
    }
    for (;;) {
        if (npre) op = FETCH8(c);
        if (l64 && (op & 0xF0) == 0x40) { c->rex = op; if (++npre > 14) EXC_GP(c, 0); continue; }
        switch (op) {
        case 0x26: if (!l64) c->segpre = VM_ES; c->rex = 0; break;
        case 0x2E: if (!l64) c->segpre = VM_CS; c->rex = 0; break;
        case 0x36: if (!l64) c->segpre = VM_SS; c->rex = 0; break;
        case 0x3E: if (!l64) c->segpre = VM_DS; c->rex = 0; break;
        case 0x64: c->segpre = VM_FS; c->rex = 0; break;
        case 0x65: c->segpre = VM_GS; c->rex = 0; break;
        case 0x66: o66 = 1; c->rex = 0; break;
        case 0x67: a67 = 1; c->rex = 0; break;
        case 0xF0: c->lock = 1; c->rex = 0; break;
        case 0xF2: c->rep = 2; c->rex = 0; break;
        case 0xF3: c->rep = 1; c->rex = 0; break;
        default: goto decoded;
        }
        if (++npre > 14) EXC_GP(c, 0);
    }
decoded:;
    c->o66 = o66;
    sz = l64 ? ((c->rex & 8) ? 8 : o66 ? 2 : 4) : ((big != o66) ? 4 : 2);
    c->asz = l64 ? (a67 ? 4 : 8) : ((big != a67) ? 4 : 2);
    c->osz32 = sz == 4;
    dsz = l64 ? (((c->rex & 8) || !o66) ? 8 : 2) : sz;   /* Stapel-/Sprungoperanden: im 64-Bit-Modus 64 Bit */
    rsz = l64 ? 8 : sz;                                   /* Breite relativer Spruenge */
    if (l64 && vm_inv64(op)) EXC_UD(c);
fertig_deko:;
    if (c->lock) {     /* LOCK nur bei Speicherziel der Befehle ADD..XOR, NOT/NEG, INC/DEC, XCHG, BTS/BTR/BTC (Register-Form prueft vm_modrm) */
        int ok = 0;
        if (op < 0x40 && (op & 7) < 2 && (op >> 3) != 7) ok = 1;
        else if (op >= 0x80 && op <= 0x83) ok = 1;
        else if (op == 0xF6 || op == 0xF7 || op == 0xFE || op == 0xFF || op == 0x86 || op == 0x87 || op == 0x0F) ok = 1;
        if (!ok) EXC_UD(c);
    }
    vm_ea e;
    switch (op) {
    /* ---- ALU-Block 00..3F ---- */
    case 0x00: case 0x01: case 0x02: case 0x03: case 0x04: case 0x05:
    case 0x08: case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D:
    case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: case 0x15:
    case 0x18: case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D:
    case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25:
    case 0x28: case 0x29: case 0x2A: case 0x2B: case 0x2C: case 0x2D:
    case 0x30: case 0x31: case 0x32: case 0x33: case 0x34: case 0x35:
    case 0x38: case 0x39: case 0x3A: case 0x3B: case 0x3C: case 0x3D: {
        int alu = op >> 3, form = op & 7;
        int s = (form & 1) ? sz : 1;
        if (form < 4) {
            vm_modrm(c, &e);
            if (form < 2) { /* Eb,Gb / Ev,Gv */
                uint64_t a = vm_ea_get(c, &e, s), b = vm_getreg(c, e.reg, s);
                uint64_t r = vm_alu(c, alu, a, b, s);
                if (alu != 7) vm_ea_put(c, &e, r, s);
            } else {        /* Gb,Eb / Gv,Ev */
                uint64_t a = vm_getreg(c, e.reg, s), b = vm_ea_get(c, &e, s);
                uint64_t r = vm_alu(c, alu, a, b, s);
                if (alu != 7) vm_setreg(c, e.reg, r, s);
            }
        } else {            /* AL,Ib / eAX,Iv */
            uint64_t imm = vm_imm(c, s);
            uint64_t r = vm_alu(c, alu, vm_getreg(c, 0, s), imm, s);
            if (alu != 7) vm_setreg(c, 0, r, s);
        }
        return; }
    case 0x06: vm_push(c, c->s[VM_ES].sel, sz); return;
    case 0x0E: vm_push(c, c->s[VM_CS].sel, sz); return;
    case 0x16: vm_push(c, c->s[VM_SS].sel, sz); return;
    case 0x1E: vm_push(c, c->s[VM_DS].sel, sz); return;
    case 0x07: { uint64_t v = vm_pop_w(c, sz); vm_segload(c, VM_ES, (uint16_t)v); return; }
    case 0x17: { uint64_t v = vm_pop_w(c, sz); vm_segload(c, VM_SS, (uint16_t)v); c->int_shadow = 1; return; }
    case 0x1F: { uint64_t v = vm_pop_w(c, sz); vm_segload(c, VM_DS, (uint16_t)v); return; }
    case 0x27: { /* DAA */
        uint32_t al = c->r[0] & 0xFF, oal = al; uint32_t f = c->eflags, cf = f & VMF_CF; f &= ~(VMF_CF | VMF_AF);
        if ((al & 0xF) > 9 || (f & VMF_AF) || (c->eflags & VMF_AF)) { al += 6; f |= VMF_AF; if (cf || al > 0xFF) f |= VMF_CF; }
        if (oal > 0x99 || cf) { al += 0x60; f |= VMF_CF; }
        c->eflags = f; vm_setreg(c, 0, al, 1); vm_szp(c, al, 1); return; }
    case 0x2F: { /* DAS */
        uint32_t al = c->r[0] & 0xFF, oal = al; uint32_t f = c->eflags, cf = f & VMF_CF, oaf = f & VMF_AF; f &= ~(VMF_CF | VMF_AF);
        if ((al & 0xF) > 9 || oaf) { al -= 6; f |= VMF_AF; if (cf || oal < 6) f |= VMF_CF; }
        if (oal > 0x99 || cf) { al -= 0x60; f |= VMF_CF; }
        c->eflags = f; vm_setreg(c, 0, al, 1); vm_szp(c, al, 1); return; }
    case 0x37: { /* AAA */
        uint32_t ax = c->r[0] & 0xFFFF;
        if ((ax & 0xF) > 9 || (c->eflags & VMF_AF)) { ax += 0x106; c->eflags |= VMF_AF | VMF_CF; } else c->eflags &= ~(VMF_AF | VMF_CF);
        ax &= 0xFF0F; vm_setreg(c, 0, ax, 2); vm_szp(c, ax, 1); return; }
    case 0x3F: { /* AAS */
        uint32_t ax = c->r[0] & 0xFFFF;
        if ((ax & 0xF) > 9 || (c->eflags & VMF_AF)) { ax = (ax - 6) & 0xFFFF; ax = (ax & 0x00FF) | (((ax >> 8) - 1) << 8 & 0xFF00); c->eflags |= VMF_AF | VMF_CF; } else c->eflags &= ~(VMF_AF | VMF_CF);
        ax &= 0xFF0F; vm_setreg(c, 0, ax, 2); vm_szp(c, ax, 1); return; }
    case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
        vm_setreg(c, op & 7, vm_inc(c, vm_getreg(c, op & 7, sz), sz), sz); return;
    case 0x48: case 0x49: case 0x4A: case 0x4B: case 0x4C: case 0x4D: case 0x4E: case 0x4F:
        vm_setreg(c, op & 7, vm_dec(c, vm_getreg(c, op & 7, sz), sz), sz); return;
    case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57: {
        int rn = (op & 7) | RB(c);
        vm_push(c, vm_getreg(c, rn, dsz), dsz); return; }
    case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x5C: case 0x5D: case 0x5E: case 0x5F: {
        int rn = (op & 7) | RB(c);
        uint64_t v = vm_pop(c, dsz); vm_setreg(c, rn, v, dsz); return; }
    case 0x60: { /* PUSHA */
        uint32_t sp0 = (uint32_t)vm_getreg(c, VM_ESP, sz);
        uint32_t ss_sp = c->s[VM_SS].big ? (uint32_t)c->r[VM_ESP] : (uint32_t)(c->r[VM_ESP] & 0xFFFF);
        uint32_t regs[8] = { (uint32_t)vm_getreg(c, 0, sz), (uint32_t)vm_getreg(c, 1, sz), (uint32_t)vm_getreg(c, 2, sz), (uint32_t)vm_getreg(c, 3, sz), sp0, (uint32_t)vm_getreg(c, 5, sz), (uint32_t)vm_getreg(c, 6, sz), (uint32_t)vm_getreg(c, 7, sz) };
        /* alle Zugriffe pruefen, bevor ESP sich aendert */
        for (int i = 0; i < 8; i++) {
            uint32_t a = c->s[VM_SS].big ? ss_sp - (uint32_t)(i + 1) * (uint32_t)sz : (uint16_t)(ss_sp - (uint32_t)(i + 1) * (uint32_t)sz);
            vm_wr(c, VM_SS, a, regs[i], sz);
        }
        if (c->s[VM_SS].big) c->r[VM_ESP] = (uint32_t)(c->r[VM_ESP] - 8u * (uint32_t)sz); else c->r[VM_ESP] = (c->r[VM_ESP] & ~0xFFFFull) | ((c->r[VM_ESP] - 8u * (uint32_t)sz) & 0xFFFF);
        return; }
    case 0x61: { /* POPA */
        uint32_t ss_sp = c->s[VM_SS].big ? (uint32_t)c->r[VM_ESP] : (uint32_t)(c->r[VM_ESP] & 0xFFFF);
        uint32_t v[8];
        for (int i = 0; i < 8; i++) {
            uint32_t a = c->s[VM_SS].big ? ss_sp + (uint32_t)i * (uint32_t)sz : (uint16_t)(ss_sp + (uint32_t)i * (uint32_t)sz);
            v[i] = (uint32_t)vm_rd(c, VM_SS, a, sz);
        }
        for (int i = 7; i >= 0; i--) if (i != 3) vm_setreg(c, 7 - i, v[i], sz);   /* v[0] = EDI ... v[7] = EAX */
        if (c->s[VM_SS].big) c->r[VM_ESP] = (uint32_t)(c->r[VM_ESP] + 8u * (uint32_t)sz); else {
            uint64_t hi = sz == 4 ? (uint64_t)(v[3] & 0xFFFF0000u) : (c->r[VM_ESP] & 0xFFFF0000u);   /* 386: die obere Haelfte kommt bei POPAD aus dem ESP-Platz */
            c->r[VM_ESP] = hi | ((c->r[VM_ESP] + 8u * (uint32_t)sz) & 0xFFFF);
        }
        return; }
    case 0x62: { /* BOUND */
        vm_modrm(c, &e); if (!e.ismem) EXC_UD(c);
        int32_t lo, hi, ix;
        if (sz == 2) { lo = (int16_t)vm_rd(c, e.sg, e.off, 2); hi = (int16_t)vm_rd(c, e.sg, e.off + 2, 2); ix = (int16_t)vm_getreg(c, e.reg, 2); }
        else { lo = (int32_t)vm_rd(c, e.sg, e.off, 4); hi = (int32_t)vm_rd(c, e.sg, e.off + 4, 4); ix = (int32_t)vm_getreg(c, e.reg, 4); }
        if (ix < lo || ix > hi) vm_exc(c, 5, 0, 0);
        return; }
    case 0x63:
        if (l64) {      /* MOVSXD */
            vm_modrm(c, &e);
            uint64_t v = vm_ea_get(c, &e, 4);
            vm_setreg(c, e.reg, sz == 8 ? (uint64_t)(int64_t)(int32_t)v : v, sz);
            return;
        }
        vm_arpl(c); return;
    case 0x68: { uint64_t v = vm_imm(c, dsz == 2 ? 2 : 4); if (dsz == 8) v = (uint64_t)(int64_t)(int32_t)v; vm_push(c, v, dsz); return; }
    case 0x6A: { uint64_t v = vm_sx8(FETCH8(c), dsz); vm_push(c, v, dsz); return; }
    case 0x69: case 0x6B: {
        vm_modrm_i(c, &e, op == 0x69 ? vm_immlen(sz) : 1);
        uint64_t src = vm_ea_get(c, &e, sz);
        uint64_t imm = (op == 0x69) ? vm_imm(c, sz) : vm_sx8(FETCH8(c), sz);
        vm_setreg(c, e.reg, vm_imul2(c, src, imm, sz), sz); return; }
    case 0x6C: case 0x6D: vm_string(c, op, op == 0x6C ? 1 : (sz == 2 ? 2 : 4)); return;
    case 0x6E: case 0x6F: vm_string(c, op, op == 0x6E ? 1 : (sz == 2 ? 2 : 4)); return;
    case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77:
    case 0x78: case 0x79: case 0x7A: case 0x7B: case 0x7C: case 0x7D: case 0x7E: case 0x7F: {
        int64_t rel = (int8_t)FETCH8(c);
        if (vm_cond(c, op & 15)) vm_jmp_near(c, c->eip + (uint64_t)rel, rsz);
        return; }
    case 0x80: case 0x81: case 0x82: case 0x83: {
        int s = (op & 1) ? sz : 1;
        vm_modrm_i(c, &e, op == 0x81 ? vm_immlen(sz) : 1);
        uint64_t imm = (op == 0x81) ? vm_imm(c, sz) : (op == 0x83 ? vm_sx8(FETCH8(c), sz) : FETCH8(c));
        if (c->lock && e.reg == 7) EXC_UD(c);
        uint64_t a = vm_ea_get(c, &e, s);
        uint64_t r = vm_alu(c, e.reg & 7, a, imm, s);
        if ((e.reg & 7) != 7) vm_ea_put(c, &e, r, s);
        return; }
    case 0x84: case 0x85: {
        int s = (op & 1) ? sz : 1; vm_modrm(c, &e);
        vm_alu(c, 4, vm_ea_get(c, &e, s), vm_getreg(c, e.reg, s), s); return; }
    case 0x86: case 0x87: {
        int s = (op & 1) ? sz : 1; vm_modrm(c, &e);
        uint64_t a = vm_ea_get(c, &e, s), b = vm_getreg(c, e.reg, s);
        vm_ea_put(c, &e, b, s); vm_setreg(c, e.reg, a, s); return; }
    case 0x88: case 0x89: { int s = (op & 1) ? sz : 1; vm_modrm(c, &e); vm_ea_put(c, &e, vm_getreg(c, e.reg, s), s); return; }
    case 0x8A: case 0x8B: { int s = (op & 1) ? sz : 1; vm_modrm(c, &e); vm_setreg(c, e.reg, vm_ea_get(c, &e, s), s); return; }
    case 0x8C: {
        vm_modrm(c, &e); if (e.reg > 5) EXC_UD(c);
        uint64_t v = c->s[e.reg].sel;
        if (e.ismem) vm_wr(c, e.sg, e.off, v, 2); else vm_setreg(c, e.rm, v, sz);
        return; }
    case 0x8D: {
        vm_modrm(c, &e); if (!e.ismem) EXC_UD(c);
        vm_setreg(c, e.reg, e.off, sz); return; }
    case 0x8E: {
        vm_modrm(c, &e); if (e.reg > 5 || e.reg == VM_CS) EXC_UD(c);
        uint64_t v = vm_ea_get(c, &e, 2);
        vm_segload(c, e.reg, (uint16_t)v);
        if (e.reg == VM_SS) c->int_shadow = 1;
        return; }
    case 0x8F: {
        vm_modrm(c, &e); if ((e.reg & 7) != 0) EXC_UD(c);
        uint64_t v = vm_pop(c, dsz);
        if (e.ismem && e.esp_base) {   /* 386: Adresse mit ESP-Basis wird nach dem Pop berechnet */
            e.off += (uint64_t)dsz;
            if (c->asz == 2) e.off &= 0xFFFF; else if (c->asz == 4) e.off = (uint32_t)e.off;
        }
        vm_ea_put(c, &e, v, dsz); return; }
    case 0x90:
        if (!(c->rex & 1)) return;      /* NOP / PAUSE */
        /* fall through: XCHG r8, rAX */
    case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97: {
        int rn = (op & 7) | RB(c);
        uint64_t a = vm_getreg(c, 0, sz), b = vm_getreg(c, rn, sz);
        vm_setreg(c, 0, b, sz); vm_setreg(c, rn, a, sz); return; }
    case 0x98:
        if (sz == 8) c->r[0] = (uint64_t)(int64_t)(int32_t)c->r[0];
        else if (sz == 4) c->r[0] = (uint32_t)(int32_t)(int16_t)c->r[0];
        else vm_setreg(c, 0, (uint32_t)(int32_t)(int8_t)c->r[0] & 0xFFFF, 2);
        return;
    case 0x99:
        if (sz == 8) c->r[VM_EDX] = ((int64_t)c->r[0] < 0) ? ~0ull : 0;
        else if (sz == 4) c->r[VM_EDX] = (c->r[0] & 0x80000000u) ? 0xFFFFFFFFu : 0;
        else vm_setreg(c, VM_EDX, (c->r[0] & 0x8000) ? 0xFFFF : 0, 2);
        return;
    case 0x9A: { /* CALL far */
        uint32_t o = sz == 2 ? FETCH16(c) : FETCH32(c); uint16_t sel = FETCH16(c);
        vm_far_call(c, sel, o, sz); return; }
    case 0x9B: return;
    case 0x9C: if (vm_v86(c) && vm_iopl(c) < 3) EXC_GP(c, 0); vm_push(c, vm_flags_image(c), dsz); return;
    case 0x9D: {
        if (vm_v86(c) && vm_iopl(c) < 3) EXC_GP(c, 0);
        uint64_t v = vm_pop(c, dsz); uint32_t m = vm_popf_mask(c);
        if (dsz == 2) m &= 0xFFFF;
        c->eflags = ((c->eflags & ~m) | ((uint32_t)v & m)) | 2; return; }
    case 0x9E: { uint32_t ah = (c->r[0] >> 8) & 0xFF; c->eflags = (c->eflags & ~0xD5u) | (ah & 0xD5) | 2; return; }
    case 0x9F: vm_setreg(c, 4, (c->eflags & 0xFF) | 2, 1); return;
    case 0xA0: case 0xA1: case 0xA2: case 0xA3: {
        int s = (op & 1) ? sz : 1;
        uint64_t off = c->asz == 8 ? FETCH64(c) : c->asz == 4 ? FETCH32(c) : FETCH16(c);
        int sg = c->segpre >= 0 ? c->segpre : VM_DS;
        if (op < 0xA2) vm_setreg(c, 0, vm_rd(c, sg, off, s), s); else vm_wr(c, sg, off, vm_getreg(c, 0, s), s);
        return; }
    case 0xA4: case 0xA6: case 0xAA: case 0xAC: case 0xAE: vm_string(c, op, 1); return;
    case 0xA5: case 0xA7: case 0xAB: case 0xAD: case 0xAF: vm_string(c, op, sz); return;
    case 0xA8: vm_alu(c, 4, c->r[0] & 0xFF, FETCH8(c), 1); return;
    case 0xA9: { uint64_t imm = vm_imm(c, sz); vm_alu(c, 4, vm_getreg(c, 0, sz), imm, sz); return; }
    case 0xB0: case 0xB1: case 0xB2: case 0xB3: case 0xB4: case 0xB5: case 0xB6: case 0xB7:
        vm_setreg(c, (op & 7) | RB(c), FETCH8(c), 1); return;
    case 0xB8: case 0xB9: case 0xBA: case 0xBB: case 0xBC: case 0xBD: case 0xBE: case 0xBF:
        vm_setreg(c, (op & 7) | RB(c), sz == 8 ? FETCH64(c) : sz == 2 ? FETCH16(c) : FETCH32(c), sz); return;
    case 0xC0: case 0xC1: case 0xD0: case 0xD1: case 0xD2: case 0xD3: {
        int s = (op & 1) ? sz : 1;
        vm_modrm_i(c, &e, op < 0xD0 ? 1 : 0);
        unsigned cnt = (op < 0xD0) ? FETCH8(c) : (op < 0xD2 ? 1u : (unsigned)(c->r[VM_ECX] & 0xFF));
        uint64_t a = vm_ea_get(c, &e, s);
        uint64_t r = vm_shift(c, e.reg & 7, a, cnt, s);
        if ((cnt & (s == 8 ? 63u : 31u)) != 0 || (s == 4 && !e.ismem)) vm_ea_put(c, &e, r, s);
        return; }
    case 0xC2: { uint32_t n = FETCH16(c); uint64_t t = vm_pop(c, dsz); vm_jmp_near(c, t, dsz); vm_esp_add(c, n); return; }
    case 0xC3: { uint64_t t = vm_pop(c, dsz); vm_jmp_near(c, t, dsz); return; }
    case 0xC4: case 0xC5: {
        vm_modrm(c, &e); if (!e.ismem) EXC_UD(c);
        uint64_t o = vm_rd(c, e.sg, e.off, sz); uint64_t sel = vm_rd(c, e.sg, e.off + (uint64_t)sz, 2);
        vm_segload(c, op == 0xC4 ? VM_ES : VM_DS, (uint16_t)sel); vm_setreg(c, e.reg, o, sz); return; }
    case 0xC6: case 0xC7: {
        int s = (op & 1) ? sz : 1; vm_modrm_i(c, &e, vm_immlen(s));
        if ((e.reg & 7) != 0) EXC_UD(c);
        uint64_t imm = vm_imm(c, s);
        vm_ea_put(c, &e, imm, s); return; }
    case 0xC8: { uint32_t size = FETCH16(c); uint32_t lvl = FETCH8(c); vm_enter(c, size, lvl, dsz); return; }
    case 0xC9: {
        uint64_t wm = l64 ? ~0ull : c->s[VM_SS].big ? 0xFFFFFFFFull : 0xFFFFull;
        uint64_t bp = c->r[VM_EBP] & wm;
        uint64_t v = vm_rd(c, VM_SS, bp, dsz);
        vm_set_sp(c, (bp + (uint64_t)dsz) & wm);
        vm_setreg(c, VM_EBP, v, dsz); return; }
    case 0xCA: case 0xCB: {
        uint32_t n = (op == 0xCA) ? FETCH16(c) : 0;
        vm_far_ret(c, sz, n); return; }
    case 0xCC: vm_intr_full(c, 3, c->eip, 0, 0, 1); return;
    case 0xCD: { uint8_t n = FETCH8(c); if (vm_v86(c) && vm_iopl(c) < 3) EXC_GP(c, 0); vm_intr_full(c, n, c->eip, 0, 0, 1); return; }
    case 0xCE: if (c->eflags & VMF_OF) vm_intr_full(c, 4, c->eip, 0, 0, 1); return;
    case 0xCF: vm_iret(c, sz); return;
    case 0xD4: { uint32_t b = FETCH8(c); if (b == 0) EXC_DE(c); uint32_t al = c->r[0] & 0xFF; vm_setreg(c, 0, ((al / b) << 8) | (al % b), 2); c->eflags &= ~(VMF_CF | VMF_AF | VMF_OF); vm_szp(c, c->r[0], 1); return; }
    case 0xD5: { uint32_t b = FETCH8(c); uint32_t al = c->r[0] & 0xFF, ah = (c->r[0] >> 8) & 0xFF; uint32_t r = (al + ah * b) & 0xFF; vm_setreg(c, 0, r, 2); c->eflags &= ~(VMF_CF | VMF_AF | VMF_OF); vm_szp(c, r, 1); return; }
    case 0xD6: vm_setreg(c, 0, (c->eflags & VMF_CF) ? 0xFF : 0, 1); return;   /* SALC */
    case 0xD7: { uint64_t o = (vm_a_get(c, VM_EBX) + (c->r[0] & 0xFF)) & vm_amask(c); int sg = c->segpre >= 0 ? c->segpre : VM_DS; vm_setreg(c, 0, vm_rd(c, sg, o, 1), 1); return; }
    case 0xD8: case 0xD9: case 0xDA: case 0xDB: case 0xDC: case 0xDD: case 0xDE: case 0xDF:
        if (c->gen < 4 && !c->fpu) { if (c->cr0 & 0xC) vm_exc(c, 7, 0, 0); vm_modrm(c, &e); return; }
        vm_fpu(c, op, sz); return;
    case 0xE0: case 0xE1: case 0xE2: case 0xE3: {
        int64_t rel = (int8_t)FETCH8(c);
        if (op == 0xE3) { if (A_CX(c) == 0) vm_jmp_near(c, c->eip + (uint64_t)rel, rsz); return; }
        vm_set_cx(c, A_CX(c) - 1);
        int zf = (c->eflags & VMF_ZF) != 0;
        int take = A_CX(c) != 0 && (op == 0xE2 || (op == 0xE1 ? zf : !zf));
        if (take) vm_jmp_near(c, c->eip + (uint64_t)rel, rsz);
        return; }
    case 0xE4: case 0xE5: { int s = (op & 1) ? (sz == 2 ? 2 : 4) : 1; uint8_t p = FETCH8(c); vm_io_chk(c, p, s); vm_setreg(c, 0, c->io_r ? c->io_r(c->ctx, p, s) : MSK(s), s); return; }
    case 0xE6: case 0xE7: { int s = (op & 1) ? (sz == 2 ? 2 : 4) : 1; uint8_t p = FETCH8(c); vm_io_chk(c, p, s); if (c->io_w) c->io_w(c->ctx, p, (uint32_t)vm_getreg(c, 0, s), s); return; }
    case 0xEC: case 0xED: { int s = (op & 1) ? (sz == 2 ? 2 : 4) : 1; vm_io_chk(c, (uint16_t)c->r[VM_EDX], s); vm_setreg(c, 0, c->io_r ? c->io_r(c->ctx, (uint16_t)c->r[VM_EDX], s) : MSK(s), s); return; }
    case 0xEE: case 0xEF: { int s = (op & 1) ? (sz == 2 ? 2 : 4) : 1; vm_io_chk(c, (uint16_t)c->r[VM_EDX], s); if (c->io_w) c->io_w(c->ctx, (uint16_t)c->r[VM_EDX], (uint32_t)vm_getreg(c, 0, s), s); return; }
    case 0xE8: {
        int64_t rel = (!l64 && sz == 2) ? (int64_t)(int16_t)FETCH16(c) : (int64_t)(int32_t)FETCH32(c);
        uint64_t ret = c->eip;
        vm_jmp_near(c, c->eip + (uint64_t)rel, rsz);
        vm_push(c, ret, l64 ? 8 : sz); return; }
    case 0xE9: { int64_t rel = (!l64 && sz == 2) ? (int64_t)(int16_t)FETCH16(c) : (int64_t)(int32_t)FETCH32(c); vm_jmp_near(c, c->eip + (uint64_t)rel, rsz); return; }
    case 0xEA: { uint32_t o = sz == 2 ? FETCH16(c) : FETCH32(c); uint16_t sel = FETCH16(c); vm_far_jump(c, sel, o); return; }
    case 0xEB: { int64_t rel = (int8_t)FETCH8(c); vm_jmp_near(c, c->eip + (uint64_t)rel, rsz); return; }
    case 0xF1: vm_intr_deliver(c, 1, c->eip); return;
    case 0xF4: if (c->cpl) EXC_GP(c, 0); c->halted = 1; return;
    case 0xF5: c->eflags ^= VMF_CF; return;
    case 0xF6: case 0xF7: {
        int s = (op & 1) ? sz : 1;
        uint64_t sv = c->eip; uint8_t mb = FETCH8(c); c->eip = sv;     /* reg-Feld vorab, fuer die RIP-relative Adresse */
        int sub = (mb >> 3) & 7;
        vm_modrm_i(c, &e, sub < 2 ? vm_immlen(s) : 0);
        if (c->lock && (sub < 2 || sub > 3)) EXC_UD(c);
        switch (sub) {
        case 0: case 1: { uint64_t imm = vm_imm(c, s); vm_alu(c, 4, vm_ea_get(c, &e, s), imm, s); return; }
        case 2: vm_ea_put(c, &e, ~vm_ea_get(c, &e, s), s); return;
        case 3: { uint64_t a = vm_ea_get(c, &e, s); uint64_t r = vm_alu(c, 5, 0, a, s); vm_ea_put(c, &e, r, s); return; }
        default: vm_mul_div(c, sub, &e, s); return;
        } }
    case 0xF8: c->eflags &= ~VMF_CF; return;
    case 0xF9: c->eflags |= VMF_CF; return;
    case 0xFA: vm_if_chk(c); c->eflags &= ~VMF_IF; return;
    case 0xFB: vm_if_chk(c); c->eflags |= VMF_IF; c->int_shadow = 1; return;
    case 0xFC: c->eflags &= ~VMF_DF; return;
    case 0xFD: c->eflags |= VMF_DF; return;
    case 0xFE: {
        vm_modrm(c, &e);
        if ((e.reg & 7) > 1) EXC_UD(c);
        uint64_t a = vm_ea_get(c, &e, 1);
        vm_ea_put(c, &e, (e.reg & 7) == 0 ? vm_inc(c, a, 1) : vm_dec(c, a, 1), 1); return; }
    case 0xFF: {
        vm_modrm(c, &e);
        int sub = e.reg & 7;
        if (c->lock && sub > 1) EXC_UD(c);
        switch (sub) {
        case 0: { uint64_t a = vm_ea_get(c, &e, sz); vm_ea_put(c, &e, vm_inc(c, a, sz), sz); return; }
        case 1: { uint64_t a = vm_ea_get(c, &e, sz); vm_ea_put(c, &e, vm_dec(c, a, sz), sz); return; }
        case 2: { uint64_t t = vm_ea_get(c, &e, dsz); uint64_t ret = c->eip; vm_jmp_near(c, t, dsz); vm_push(c, ret, dsz); return; }
        case 3: { if (!e.ismem) EXC_UD(c); uint64_t o = vm_rd(c, e.sg, e.off, sz); uint64_t sel = vm_rd(c, e.sg, e.off + (uint64_t)sz, 2);
            vm_far_call(c, (uint16_t)sel, o, sz); return; }
        case 4: { uint64_t t = vm_ea_get(c, &e, dsz); vm_jmp_near(c, t, dsz); return; }
        case 5: { if (!e.ismem) EXC_UD(c); uint64_t o = vm_rd(c, e.sg, e.off, sz); uint64_t sel = vm_rd(c, e.sg, e.off + (uint64_t)sz, 2);
            vm_far_jump(c, (uint16_t)sel, o); return; }
        case 6: { uint64_t v = vm_ea_get(c, &e, dsz); vm_push(c, v, dsz); return; }
        default: EXC_UD(c);
        } }
    case 0x0F: break;
    default: EXC_UD(c);
    }

    /* ---- Zwei-Byte-Befehle 0F xx ---- */
    op = FETCH8(c);
    if (c->lock && !(op == 0xAB || op == 0xB3 || op == 0xBB || op == 0xBA || op == 0xB0 || op == 0xB1 || op == 0xC0 || op == 0xC1 || op == 0xC7)) EXC_UD(c);
    switch (op) {
    case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
    case 0x48: case 0x49: case 0x4A: case 0x4B: case 0x4C: case 0x4D: case 0x4E: case 0x4F: {      /* CMOVcc */
        if (c->gen < 6) EXC_UD(c);
        vm_modrm(c, &e);
        uint64_t v = vm_ea_get(c, &e, sz);
        if (vm_cond(c, op & 15)) vm_setreg(c, e.reg, v, sz);
        else if (sz == 4) vm_setreg(c, e.reg, vm_getreg(c, e.reg, 4), 4);       /* 32 Bit: obere Haelfte wird auch bei nicht erfuellter Bedingung geloescht */
        return; }
    case 0x80: case 0x81: case 0x82: case 0x83: case 0x84: case 0x85: case 0x86: case 0x87:
    case 0x88: case 0x89: case 0x8A: case 0x8B: case 0x8C: case 0x8D: case 0x8E: case 0x8F: {
        int64_t rel = (!l64 && sz == 2) ? (int64_t)(int16_t)FETCH16(c) : (int64_t)(int32_t)FETCH32(c);
        if (vm_cond(c, op & 15)) vm_jmp_near(c, c->eip + (uint64_t)rel, rsz);
        return; }
    case 0x90: case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97:
    case 0x98: case 0x99: case 0x9A: case 0x9B: case 0x9C: case 0x9D: case 0x9E: case 0x9F:
        vm_modrm(c, &e); vm_ea_put(c, &e, vm_cond(c, op & 15) ? 1 : 0, 1); return;
    case 0xA0: vm_push(c, c->s[VM_FS].sel, dsz); return;
    case 0xA8: vm_push(c, c->s[VM_GS].sel, dsz); return;
    case 0xA1: { uint64_t v = vm_pop_w(c, dsz); vm_segload(c, VM_FS, (uint16_t)v); return; }
    case 0xA9: { uint64_t v = vm_pop_w(c, dsz); vm_segload(c, VM_GS, (uint16_t)v); return; }
    case 0xA3: case 0xAB: case 0xB3: case 0xBB: {
        vm_modrm(c, &e);
        int o = op == 0xA3 ? 0 : op == 0xAB ? 1 : op == 0xB3 ? 2 : 3;
        vm_bitop(c, o, &e, vm_getreg(c, e.reg, sz), sz, 1); return; }
    case 0xBA: {
        vm_modrm_i(c, &e, 1); if ((e.reg & 7) < 4 || (c->lock && (e.reg & 7) == 4)) EXC_UD(c);
        uint8_t imm = FETCH8(c);
        vm_bitop(c, (e.reg & 7) - 4, &e, imm, sz, 0); return; }
    case 0xA4: case 0xA5: case 0xAC: case 0xAD: {
        vm_modrm_i(c, &e, (op & 1) ? 0 : 1);
        unsigned cnt = (op & 1) ? (unsigned)(c->r[VM_ECX] & 0xFF) : FETCH8(c);
        uint64_t d = vm_ea_get(c, &e, sz);
        uint64_t r = vm_shxd(c, op >= 0xAC, d, vm_getreg(c, e.reg, sz), cnt, sz);
        if ((cnt & (sz == 8 ? 63u : 31u)) != 0 || (sz == 4 && !e.ismem)) vm_ea_put(c, &e, r, sz);
        return; }
    case 0xAF: { vm_modrm(c, &e); uint64_t a = vm_getreg(c, e.reg, sz), b = vm_ea_get(c, &e, sz); vm_setreg(c, e.reg, vm_imul2(c, a, b, sz), sz); return; }
    case 0xB2: case 0xB4: case 0xB5: {
        vm_modrm(c, &e); if (!e.ismem) EXC_UD(c);
        uint64_t o = vm_rd(c, e.sg, e.off, sz); uint64_t sel = vm_rd(c, e.sg, e.off + (uint64_t)sz, 2);
        vm_segload(c, op == 0xB2 ? VM_SS : (op == 0xB4 ? VM_FS : VM_GS), (uint16_t)sel);
        if (op == 0xB2) c->int_shadow = 1;
        vm_setreg(c, e.reg, o, sz); return; }
    case 0xB6: case 0xB7: { vm_modrm(c, &e); uint64_t v = vm_ea_get(c, &e, op == 0xB6 ? 1 : 2); vm_setreg(c, e.reg, v, sz); return; }
    case 0xB8: {       /* POPCNT */
        if (c->rep != 1 || c->gen < 6) EXC_UD(c);
        vm_modrm(c, &e);
        uint64_t v = vm_ea_get(c, &e, sz) & MSK(sz);
        c->eflags &= ~ARITH_FL; if (v == 0) c->eflags |= VMF_ZF;
        vm_setreg(c, e.reg, (uint64_t)vm_popcnt64(v), sz); return; }
    case 0xBE: case 0xBF: {
        vm_modrm(c, &e);
        uint64_t v = vm_ea_get(c, &e, op == 0xBE ? 1 : 2);
        v = op == 0xBE ? (uint64_t)(int64_t)(int8_t)v : (uint64_t)(int64_t)(int16_t)v;
        vm_setreg(c, e.reg, v & MSK(sz), sz); return; }
    case 0xBC: case 0xBD: {
        vm_modrm(c, &e);
        uint64_t v = vm_ea_get(c, &e, sz) & MSK(sz);
        if (v == 0) { c->eflags |= VMF_ZF; return; }
        c->eflags &= ~VMF_ZF;
        uint64_t r = op == 0xBC ? (uint64_t)__builtin_ctzll(v) : (uint64_t)(63 - __builtin_clzll(v));
        vm_setreg(c, e.reg, r, sz); return; }
    case 0x38: vm_op0f38(c, sz); return;
    case 0x3A: vm_op0f3a(c, sz); return;
    default: if (vm_op0f_ext(c, op, sz)) return; if (vm_op0f_sse(c, op, sz)) return; EXC_UD(c);
    }
}

/* ---------------------------------------------------------------- Systembefehle der 0F-Tabelle */
static void vm_cpuid(vm_cpu* c) {
    uint32_t leaf = (uint32_t)c->r[VM_EAX], sub = (uint32_t)c->r[VM_ECX], a = 0, b = 0, cx = 0, d = 0;
    uint32_t ncpu = c->ncpu ? c->ncpu : 1;
    if (leaf == 0) { a = c->gen >= 6 ? 0xBu : 1u; b = 0x756E6547u; d = 0x49656E69u; cx = 0x6C65746Eu; }
    else if (leaf == 1) {
        a = c->gen >= 6 ? 0x000006F2u : c->gen >= 5 ? 0x00000513u : 0x00000480u;
        d = (c->fpu ? 1u : 0u);
        if (c->gen >= 5) d |= 0x8u | 0x10u | 0x20u | 0x100u;                 /* PSE, TSC, MSR, CX8 */
        if (c->gen >= 6) d |= 0x40u | 0x800u | 0x8000u | 0x80000u | c->cpuid_edx_extra;   /* PAE, SEP, CMOV, CLFLUSH (+ FXSR/SSE/SSE2) */
        if (c->gen >= 6) {
            b = 0x00000800u | (ncpu << 16) | (c->apic_id << 24);   /* CLFLUSH-Zeile 64 Byte, logische CPUs, APIC-ID */
            cx = c->cpuid_ecx_extra | 0x2000u;                      /* CX16 */
            if (ncpu > 1) d |= 1u << 28;                            /* HTT: Mehrkernanzeige */
        }
    }
    else if (c->gen >= 6 && leaf == 2) { a = 0x00feff01u; }          /* "keine Cache-Angaben, Leaf 4 benutzen" */
    else if (c->gen >= 6 && leaf == 4) {
        if (sub == 0)      { a = 0x00000121u | ((ncpu - 1) << 26); b = 0x01C0003Fu; cx = 63; d = 1; }   /* L1 Daten 32 KiB */
        else if (sub == 1) { a = 0x00000122u | ((ncpu - 1) << 26); b = 0x01C0003Fu; cx = 63; d = 1; }   /* L1 Befehle 32 KiB */
        else if (sub == 2) { a = 0x00000143u | ((ncpu - 1) << 26); b = 0x03C0003Fu; cx = 4095; d = 1; } /* L2 4 MiB */
    }
    else if (c->gen >= 6 && leaf == 7) { }                           /* keine erweiterten Merkmale */
    else if (c->gen >= 6 && leaf == 0xB) {
        d = c->apic_id;
        if (sub == 0)      { a = 0; b = 1; cx = 0x100u; }             /* Ebene 0: SMT, 1 Thread */
        else if (sub == 1) { a = ncpu > 1 ? 8u : 0u; b = ncpu; cx = 0x201u; }   /* Ebene 1: Kerne */
        else cx = sub;
    }
    else if (c->gen >= 6 && leaf == 0x80000000u) { a = 0x80000008u; }
    else if (c->gen >= 6 && leaf == 0x80000001u) { d = 0x800u | 0x100000u | 0x20000000u; cx = 1u; }   /* SYSCALL, NX, LM; LAHF/SAHF */
    else if (c->gen >= 6 && leaf >= 0x80000002u && leaf <= 0x80000004u) {
        static const char nm[49] = "Win95OS Virtual CPU                             ";
        const unsigned char* q = (const unsigned char*)nm + (leaf - 0x80000002u) * 16;
        a = q[0] | q[1] << 8 | q[2] << 16 | (uint32_t)q[3] << 24; b = q[4] | q[5] << 8 | q[6] << 16 | (uint32_t)q[7] << 24;
        cx = q[8] | q[9] << 8 | q[10] << 16 | (uint32_t)q[11] << 24; d = q[12] | q[13] << 8 | q[14] << 16 | (uint32_t)q[15] << 24;
    }
    else if (c->gen >= 6 && leaf == 0x80000008u) { a = 0x3024u; }
    c->r[VM_EAX] = a; c->r[VM_EBX] = b; c->r[VM_ECX] = cx; c->r[VM_EDX] = d;
}

/* Segment fuer SYSCALL/SYSENTER: flache Segmente */
static void vm_flat_seg(vm_seg* s, uint16_t sel, int code, int lng, int dpl) {
    s->sel = sel; s->base = 0; s->limit = 0xFFFFFFFFu; s->big = lng ? 0 : 1; s->lng = (uint8_t)lng;
    s->acc = (uint8_t)(0x93 | (code ? 0x08 : 0) | (dpl << 5));
    s->fl = (uint8_t)(code ? (VM_FL_CODE | VM_FL_R) : (VM_FL_R | VM_FL_W));
}

static int vm_op0f_ext(vm_cpu* c, uint8_t op, int sz) {
    vm_ea e;
    switch (op) {
    case 0x00: {
        if (!vm_pe(c) || vm_v86(c)) EXC_UD(c);
        vm_modrm(c, &e);
        switch (e.reg & 7) {
        case 0: vm_ea_put(c, &e, c->ldt.sel, e.ismem ? 2 : sz); return 1;
        case 1: vm_ea_put(c, &e, c->tr.sel, e.ismem ? 2 : sz); return 1;
        case 2: case 3: {
            if (c->cpl) EXC_GP(c, 0);
            uint16_t sel = (uint16_t)vm_ea_get(c, &e, 2); uint32_t serr = sel & 0xFFFCu, lo, hi, top = 0; uint64_t addr;
            int wide = c->lma;
            if ((e.reg & 7) == 2) {
                if (!serr) { vm_seg_null(&c->ldt, sel); return 1; }
                if ((sel & 4) || !vm_desc_read16(c, sel, &lo, &hi, &top, &addr, wide ? 16 : 8)) EXC_GP(c, serr);
                if (((hi >> 8) & 0x1F) != 2) EXC_GP(c, serr);
                if (!(hi & 0x8000u)) EXC_NP(c, serr);
                vm_seg_fill(&c->ldt, sel, lo, hi);
                if (wide) c->ldt.base |= (uint64_t)top << 32;
            } else {
                if (!serr) EXC_GP(c, 0);
                if ((sel & 4) || !vm_desc_read16(c, sel, &lo, &hi, &top, &addr, wide ? 16 : 8)) EXC_GP(c, serr);
                int t = (int)((hi >> 8) & 0x1F);
                if (wide ? t != 9 : (t != 1 && t != 9)) EXC_GP(c, serr);
                if (!(hi & 0x8000u)) EXC_NP(c, serr);
                hi |= 0x200;                                  /* belegt */
                int os = c->sup; c->sup = 1; vm_lw(c, addr + 5, (hi >> 8) & 0xFF, 1); c->sup = os;
                vm_seg_fill(&c->tr, sel, lo, hi);
                if (wide) c->tr.base |= (uint64_t)top << 32;
            }
            return 1; }
        case 4: case 5: {
            uint16_t sel = (uint16_t)vm_ea_get(c, &e, 2); uint32_t lo, hi; uint64_t addr; int ok = 0;
            if (vm_sel_ok(c, sel, &lo, &hi, &addr)) {
                uint8_t acc = (uint8_t)((hi >> 8) & 0xFF);
                if (acc & 0x10) ok = ((e.reg & 7) == 4) ? (!(acc & 8) || (acc & 2)) : (!(acc & 8) && (acc & 2));
            }
            vm_cpu_zf(c, ok); return 1; }
        default: EXC_UD(c);
        } }
    case 0x01: {
        vm_modrm(c, &e);
        int sub = e.reg & 7;
        if (!e.ismem) {
            int rm = e.rm & 7;
            if (sub == 7 && rm == 0) {            /* SWAPGS */
                if (!c->l64) EXC_UD(c);
                if (c->cpl) EXC_GP(c, 0);
                uint64_t t = c->s[VM_GS].base; c->s[VM_GS].base = c->kgsbase; c->kgsbase = t; return 1;
            }
            if (sub == 7 && rm == 1 && c->gen >= 6) {     /* RDTSCP */
                uint64_t t = c->tsc; uint64_t* p = vm_msr(c, 0x10, 0); if (p) t += *p;
                c->r[VM_EAX] = (uint32_t)t; c->r[VM_EDX] = (uint32_t)(t >> 32); c->r[VM_ECX] = 0; return 1;
            }
            if (sub == 4) { vm_ea_put(c, &e, c->cr0 & 0xFFFF, sz); return 1; }
            if (sub == 6) { if (c->cpl) EXC_GP(c, 0); c->cr0 = (c->cr0 & ~0xFull) | (c->r[e.rm] & 0xF) | (c->cr0 & 1u); return 1; }
            EXC_UD(c);
        }
        switch (sub) {
        case 0: case 1: {
            uint64_t lim = sub == 0 ? c->gdt_limit : c->idt_limit, base = sub == 0 ? c->gdt_base : c->idt_base;
            vm_wr(c, e.sg, e.off, lim, 2);
            if (c->l64) vm_wr(c, e.sg, e.off + 2, base, 8);
            else vm_wr(c, e.sg, e.off + 2, sz == 2 ? (base & 0x00FFFFFFu) | 0xFF000000u : base, 4);
            return 1; }
        case 2: case 3: {
            if (c->cpl) EXC_GP(c, 0);
            uint32_t lim = (uint32_t)vm_rd(c, e.sg, e.off, 2);
            uint64_t base = c->l64 ? vm_rd(c, e.sg, e.off + 2, 8) : vm_rd(c, e.sg, e.off + 2, 4);
            if (!c->l64 && sz == 2) base &= 0x00FFFFFFu;
            if (sub == 2) { c->gdt_limit = lim; c->gdt_base = base; } else { c->idt_limit = lim; c->idt_base = base; }
            return 1; }
        case 4: vm_ea_put(c, &e, c->cr0 & 0xFFFF, 2); return 1;
        case 6: {
            if (c->cpl) EXC_GP(c, 0);
            uint32_t v = (uint32_t)vm_ea_get(c, &e, 2);
            c->cr0 = (c->cr0 & ~0xFull) | (v & 0xF) | (c->cr0 & 1u); return 1; }
        case 7:
            if (c->gen < 4) EXC_UD(c);
            if (c->cpl) EXC_GP(c, 0);
            vm_tlb_flush(c); return 1;
        default: EXC_UD(c);
        } }
    case 0x02: case 0x03: {
        if (!vm_pe(c) || vm_v86(c)) EXC_UD(c);
        vm_ea e2; vm_modrm(c, &e2);
        uint16_t sel = (uint16_t)vm_ea_get(c, &e2, 2); uint32_t lo, hi; uint64_t addr; int ok = 0; uint32_t val = 0;
        if (vm_sel_ok(c, sel, &lo, &hi, &addr)) {
            int t = (int)((hi >> 8) & 0x1F);
            if (op == 0x02) {
                ok = (t & 0x10) || t == 1 || t == 2 || t == 3 || t == 4 || t == 5 || t == 9 || t == 11 || t == 12;
                val = hi & 0x00FFFF00u;
            } else {
                ok = (t & 0x10) || t == 1 || t == 2 || t == 3 || t == 9 || t == 11;
                vm_seg tmp; vm_seg_fill(&tmp, sel, lo, hi); val = tmp.limit;
            }
        }
        if (ok) vm_setreg(c, e2.reg, val, sz == 2 ? 2 : 4);
        vm_cpu_zf(c, ok); return 1; }
    case 0x05: {                                                /* SYSCALL */
        if (!c->lma || !(c->efer & VM_EFER_SCE)) EXC_UD(c);
        uint64_t rip = c->eip;
        c->r[VM_ECX] = rip; c->r[11] = c->eflags & ~VMF_RF;
        uint16_t cs = (uint16_t)((c->star >> 32) & 0xFFFC);
        int comp64 = c->l64;
        c->eflags &= ~((uint32_t)c->sfmask | VMF_RF); c->eflags |= 2;
        vm_flat_seg(&c->s[VM_CS], cs, 1, comp64, 0);
        vm_flat_seg(&c->s[VM_SS], (uint16_t)(cs + 8), 0, 0, 0);
        c->cpl = 0; vm_mode(c);
        c->eip = comp64 ? c->lstar : (c->cstar & 0xFFFFFFFFull);
        return 1; }
    case 0x07: {                                                /* SYSRET */
        if (!c->l64 && !c->lma) EXC_UD(c);
        if (!(c->efer & VM_EFER_SCE)) EXC_UD(c);
        if (c->cpl) EXC_GP(c, 0);
        uint16_t base = (uint16_t)(c->star >> 48);
        int w = sz == 8;
        uint64_t rip = w ? c->r[VM_ECX] : (uint32_t)c->r[VM_ECX];
        if (w) { uint64_t h = rip >> 47; if (h != 0 && h != 0x1FFFF) EXC_GP(c, 0); }
        c->eflags = (uint32_t)((c->r[11] & 0x3C7FD7ull) | 2ull);
        vm_flat_seg(&c->s[VM_CS], (uint16_t)((w ? base + 16 : base) | 3), 1, w, 3);
        vm_flat_seg(&c->s[VM_SS], (uint16_t)((base + 8) | 3), 0, 0, 3);
        c->cpl = 3; vm_mode(c); c->eip = rip;
        return 1; }
    case 0x34: {                                                /* SYSENTER */
        if (c->gen < 6 || !vm_pe(c)) EXC_UD(c);
        if ((c->sysenter_cs & 0xFFFC) == 0) EXC_GP(c, 0);
        c->eflags &= ~(VMF_VM | VMF_IF | VMF_RF);
        vm_flat_seg(&c->s[VM_CS], (uint16_t)(c->sysenter_cs & 0xFFFC), 1, c->lma, 0);
        vm_flat_seg(&c->s[VM_SS], (uint16_t)((c->sysenter_cs & 0xFFFC) + 8), 0, 0, 0);
        c->cpl = 0; vm_mode(c);
        c->r[VM_ESP] = c->lma ? c->sysenter_esp : (uint32_t)c->sysenter_esp;
        c->eip = c->lma ? c->sysenter_eip : (uint32_t)c->sysenter_eip;
        return 1; }
    case 0x35: {                                                /* SYSEXIT */
        if (c->gen < 6 || !vm_pe(c)) EXC_UD(c);
        if ((c->sysenter_cs & 0xFFFC) == 0 || c->cpl) EXC_GP(c, 0);
        int w = sz == 8;
        uint16_t b = (uint16_t)(c->sysenter_cs & 0xFFFC);
        vm_flat_seg(&c->s[VM_CS], (uint16_t)((w ? b + 32 : b + 16) | 3), 1, w, 3);
        vm_flat_seg(&c->s[VM_SS], (uint16_t)((w ? b + 40 : b + 24) | 3), 0, 0, 3);
        c->cpl = 3; vm_mode(c);
        uint64_t rip = w ? c->r[VM_EDX] : (uint32_t)c->r[VM_EDX];
        c->r[VM_ESP] = w ? c->r[VM_ECX] : (uint32_t)c->r[VM_ECX]; c->eip = rip;
        return 1; }
    case 0x06: if (c->cpl) EXC_GP(c, 0); c->cr0 &= ~8ull; return 1;
    case 0x08: case 0x09: if (c->gen < 4) EXC_UD(c); if (c->cpl) EXC_GP(c, 0); return 1;
    case 0x0D: case 0x18: case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: case 0x1F:
        if (c->gen < 6 && op != 0x0D) return 0;
        vm_modrm(c, &e); return 1;                              /* Prefetch / mehrbytiges NOP */
    case 0x20: case 0x21: case 0x22: case 0x23: {
        uint8_t m = FETCH8(c); int reg = ((m >> 3) & 7) | RR(c), rm = (m & 7) | RB(c);
        if (c->cpl) EXC_GP(c, 0);
        int w = c->lma ? 8 : 4;
        if (op == 0x20) {
            uint64_t v;
            switch (reg) {
            case 0: v = c->cr0 | 0x10; break; case 2: v = c->cr2; break; case 3: v = c->cr3; break;
            case 4: if (c->gen < 5) EXC_UD(c); v = c->cr4; break;
            case 8: if (!c->lma) EXC_UD(c); v = c->cr8; break;
            default: EXC_UD(c);
            }
            vm_setreg(c, rm, v, w); return 1;
        }
        if (op == 0x22) {
            uint64_t v = vm_getreg(c, rm, w);
            switch (reg) {
            case 0: vm_set_cr0(c, v); return 1;
            case 2: c->cr2 = v; return 1;
            case 3: c->cr3 = v; vm_tlb_flush(c); return 1;
            case 4: if (c->gen < 5) EXC_UD(c);
                if (c->lma && !(v & 0x20)) EXC_GP(c, 0);
                c->cr4 = v & 0x7BFu; vm_tlb_flush(c); return 1;
            case 8: if (!c->lma) EXC_UD(c); c->cr8 = v & 0xF; return 1;
            default: EXC_UD(c);
            }
        }
        reg &= 7;
        if (reg == 4 || reg == 5) { if (c->cr4 & 8) EXC_UD(c); reg += 2; }          /* CR4.DE: DR4/5 sind ungueltig */
        if (c->dr[7] & 0x2000u) {                                                 /* GD: allgemeine Erkennung */
            c->dr[6] = (c->dr[6] & ~0xFFFFull) | (c->dr[6] & 0x1FFFu) | 0x2000u; c->dr[7] &= ~0x2000ull; vm_exc(c, 1, 0, 0);
        }
        if (op == 0x21) {
            uint64_t v = reg == 6 ? ((c->dr[6] | 0xFFFF0FF0ull) & ~0x1000ull) : reg == 7 ? (c->dr[7] | 0x400ull) : c->dr[reg];
            vm_setreg(c, rm, c->lma ? v : (uint32_t)v, w);
        } else {
            uint64_t v = vm_getreg(c, rm, w);
            if (reg >= 6 && (v >> 32)) EXC_GP(c, 0);
            if (reg < 4 && c->lma && ((v >> 47) != 0 && (v >> 47) != 0x1FFFF)) EXC_GP(c, 0);
            if (reg == 7) { v = (v & 0xFFFF2FFFull) | 0x400ull; c->dr[7] = v; c->dr7_akt = (v & 0xFF) != 0; }
            else if (reg == 6) c->dr[6] = v & 0xE00F;
            else c->dr[reg] = reg < 4 && !c->lma ? (uint32_t)v : v;
        }
        return 1; }
    case 0x30: case 0x32: {
        if (c->gen < 5) EXC_UD(c);
        if (c->cpl) EXC_GP(c, 0);
        uint32_t idx = (uint32_t)c->r[VM_ECX];
        if (op == 0x32) {
            uint64_t v = vm_rdmsr(c, idx);
            c->r[VM_EAX] = (uint32_t)v; c->r[VM_EDX] = (uint32_t)(v >> 32);
        } else {
            uint64_t v = ((uint64_t)(uint32_t)c->r[VM_EDX] << 32) | (uint32_t)c->r[VM_EAX];
            vm_wrmsr(c, idx, v);
        }
        return 1; }
    case 0x31:
        if (c->gen < 5) EXC_UD(c);
        if ((c->cr4 & 4) && c->cpl) EXC_GP(c, 0);
        { uint64_t t = c->tsc; uint64_t* p = vm_msr(c, 0x10, 0); if (p) t += *p;
          c->r[VM_EAX] = (uint32_t)t; c->r[VM_EDX] = (uint32_t)(t >> 32); }
        return 1;
    case 0xA2:
        if (c->gen < 4) EXC_UD(c);
        vm_cpuid(c);
        return 1;
    case 0xB0: case 0xB1: {
        if (c->gen < 4) EXC_UD(c);
        int s = (op & 1) ? sz : 1; vm_modrm(c, &e);
        uint64_t d = vm_ea_get(c, &e, s), a = vm_getreg(c, 0, s);
        vm_alu(c, 7, a, d, s);
        if (c->eflags & VMF_ZF) vm_ea_put(c, &e, vm_getreg(c, e.reg, s), s);
        else { if (e.ismem) vm_ea_put(c, &e, d, s); vm_setreg(c, 0, d, s); }
        return 1; }
    case 0xC0: case 0xC1: {
        if (c->gen < 4) EXC_UD(c);
        int s = (op & 1) ? sz : 1; vm_modrm(c, &e);
        uint64_t d = vm_ea_get(c, &e, s), src = vm_getreg(c, e.reg, s);
        uint64_t r = vm_alu(c, 0, d, src, s);
        vm_setreg(c, e.reg, d, s); vm_ea_put(c, &e, r, s);
        return 1; }
    case 0xC7: {
        if (c->gen < 5) EXC_UD(c);
        vm_modrm(c, &e);
        if (!e.ismem || (e.reg & 7) != 1) EXC_UD(c);
        if (sz == 8) {                                          /* CMPXCHG16B */
            if (e.off & 15) EXC_GP(c, 0);
            uint64_t lo = vm_rd(c, e.sg, e.off, 8), hi = vm_rd(c, e.sg, e.off + 8, 8);
            if (lo == c->r[VM_EAX] && hi == c->r[VM_EDX]) {
                vm_wr(c, e.sg, e.off, c->r[VM_EBX], 8); vm_wr(c, e.sg, e.off + 8, c->r[VM_ECX], 8); vm_cpu_zf(c, 1);
            } else { c->r[VM_EAX] = lo; c->r[VM_EDX] = hi; vm_cpu_zf(c, 0); }
            return 1;
        }
        uint32_t lo = (uint32_t)vm_rd(c, e.sg, e.off, 4), hi = (uint32_t)vm_rd(c, e.sg, e.off + 4, 4);
        if (lo == (uint32_t)c->r[VM_EAX] && hi == (uint32_t)c->r[VM_EDX]) {
            vm_wr(c, e.sg, e.off, (uint32_t)c->r[VM_EBX], 4); vm_wr(c, e.sg, e.off + 4, (uint32_t)c->r[VM_ECX], 4); vm_cpu_zf(c, 1);
        } else { c->r[VM_EAX] = lo; c->r[VM_EDX] = hi; vm_cpu_zf(c, 0); }
        return 1; }
    case 0xC8: case 0xC9: case 0xCA: case 0xCB: case 0xCC: case 0xCD: case 0xCE: case 0xCF: {
        if (c->gen < 4) EXC_UD(c);
        int rn = (op & 7) | RB(c);
        if (sz == 8) c->r[rn] = __builtin_bswap64(c->r[rn]);
        else c->r[rn] = __builtin_bswap32((uint32_t)c->r[rn]);
        return 1; }
    default: return 0;
    }
}

#include "vmcpu_sse.h"

/* ---------------------------------------------------------------- Zustellung, Schritt, Reset */
static void vm_deliver_exception(vm_cpu* c, int vec) {
    /* Fehler: zurueck auf den Befehlsanfang */
    c->eip = c->eip0;
    vm_intr_full(c, vec, c->eip, c->exc_err, c->exc_has_err, 0);
}

void vm_cpu_reset(vm_cpu* c) {
    for (int i = 0; i < 16; i++) c->r[i] = 0;
    c->r[VM_EDX] = 0x300;
    c->eflags = 2; c->cr0 = 0; c->cr2 = c->cr3 = c->cr4 = 0; c->cr8 = 0;
    c->efer = 0; c->star = c->lstar = c->cstar = c->sfmask = c->kgsbase = 0; c->lma = 0; c->l64 = 0;
    c->sysenter_cs = c->sysenter_esp = c->sysenter_eip = 0;
    for (int i = 0; i < 8; i++) c->dr[i] = 0;
    c->dr[6] = 0xFFFF0FF0u; c->dr[7] = 0x400u; c->dr7_akt = 0; c->dr6_pend = 0;
    for (int i = 0; i < 6; i++) { c->s[i].sel = 0; c->s[i].base = 0; c->s[i].limit = 0xFFFF; c->s[i].acc = 0x93; c->s[i].big = 0; c->s[i].lng = 0; c->s[i].fl = VM_FL_R | VM_FL_W; }
    c->s[VM_CS].fl = VM_FL_R | VM_FL_W | VM_FL_CODE;
    vm_seg_null(&c->ldt, 0); vm_seg_null(&c->tr, 0); c->sup = 0; c->tsc = 0; c->msr_n = 0; vm_tlb_flush(c); vm_finit(c);
    c->s[VM_CS].sel = 0xF000; c->s[VM_CS].base = 0xFFFF0000u; c->s[VM_CS].acc = 0x9B; c->eip = 0xFFF0;
    c->idt_base = 0; c->idt_limit = 0x3FF; c->gdt_base = 0; c->gdt_limit = 0xFFFF;
    c->cpl = 0; c->halted = 0; c->int_shadow = 0; c->shutdown = 0; c->in_exc = 0; c->rex = 0; c->asz = 2;
    for (int i = 0; i < 32; i++) c->xmm[i] = 0;
    c->mxcsr = 0x1F80;
    c->a20 = 1; c->phys_mask = VM_PHYS_A20;
    if (c->gen == 0) c->gen = 3;
}

/* Ausnahme zustellen (nach dem Abbruch eines Befehls): Zustand zurueck, dann zustellen (Doppelfehler -> Abschaltung) */
static int vm_exc_zustellen(vm_cpu* c) __attribute__((noinline));
static int vm_exc_zustellen(vm_cpu* c) {
    c->r[VM_ESP] = c->esp0; c->sup = 0; c->dr6_pend = 0; c->fn = 0;
    int vec = c->exc_vec;
    if (c->in_exc) {
        if (c->in_exc >= 2) { c->shutdown = 1; return 1; }
        c->in_exc = 2; vec = 8; c->exc_err = 0; c->exc_has_err = 1;
    } else c->in_exc = 1;
    if (__builtin_setjmp(c->jb) != 0) { c->shutdown = 1; c->in_exc = 0; return 1; }
    vm_deliver_exception(c, vec);
    c->in_exc = 0;
    return 0;
}

/* eigentlicher Befehlsschritt unter dem Schutz von setjmp; -1 = Ausnahme wurde geworfen */
static int vm_schritt_geschuetzt(vm_cpu* c, int shadow) __attribute__((noinline));
static int vm_schritt_geschuetzt(vm_cpu* c, int shadow) {
    if (__builtin_setjmp(c->jb) != 0) return -1;
    c->eip0 = c->eip; c->esp0 = c->r[VM_ESP]; c->sup = 0;
    if (!shadow && c->irq_pending && (c->eflags & VMF_IF) && c->irq_ack) {
        int v = c->irq_ack(c->ctx);
        if (v >= 0) { vm_intr_deliver(c, v, c->eip); return 0; }
    }
    if (c->hle_an && c->hle && (!vm_pe(c) || vm_v86(c)) && c->hle(c->ctx, c, c->s[VM_CS].sel, (uint32_t)c->eip)) return 0;
    int tf = (c->eflags & VMF_TF) != 0, rf = (c->eflags & VMF_RF) != 0;
    if (__builtin_expect(c->dr7_akt, 0) && !rf) {                              /* Befehlshaltepunkte (Fehler vor der Ausfuehrung) */
        uint64_t lin = c->s[VM_CS].base + c->eip, d7 = c->dr[7];
        for (int i = 0; i < 4; i++) {
            if (!((d7 >> (2 * i)) & 3) || ((d7 >> (16 + 4 * i)) & 3) || ((d7 >> (18 + 4 * i)) & 3)) continue;
            if ((c->l64 ? lin : (uint32_t)lin) == (c->l64 ? c->dr[i] : (uint32_t)c->dr[i])) {
                c->dr[6] |= 1u << i; c->eflags |= VMF_RF; c->exc_has_err = 0; c->exc_err = 0;
                if (__builtin_setjmp(c->jb) != 0) { c->shutdown = 1; c->in_exc = 0; return 1; }
                vm_deliver_exception(c, 1);
                return 0;
            }
        }
    }
    c->dr6_pend = 0;
    vm_fetch_prep(c);
    vm_exec(c);
    c->fn = 0;
    c->zaehler++; c->tsc++;
    if (rf) c->eflags &= ~VMF_RF;
    if (__builtin_expect(c->dr6_pend != 0, 0)) { c->dr[6] |= c->dr6_pend; c->dr6_pend = 0; if (!c->halted) vm_intr_deliver(c, 1, c->eip); return 0; }
    if (tf && !(c->halted)) { c->dr[6] |= 0x4000u; vm_intr_deliver(c, 1, c->eip); }
    return 0;
}

int vm_cpu_schritt(vm_cpu* c) __attribute__((noinline));
int vm_cpu_schritt(vm_cpu* c) {
    if (c->shutdown) return 1;
    int shadow = c->int_shadow; c->int_shadow = 0;
    if (c->halted) {
        if (c->irq_pending && (c->eflags & VMF_IF)) c->halted = 0; else return 0;
    }
    int r = vm_schritt_geschuetzt(c, shadow);
    if (__builtin_expect(r >= 0, 1)) return r;
    return vm_exc_zustellen(c);
}

/* Stapellauf: bis zu max Befehle mit einem einzigen setjmp. Der Schnellpfad gilt nur im Normalfall (nicht angehalten, kein
 * zustellbarer Interrupt, keine Haltepunkte, kein TF/RF, kein Interrupt-Schatten); sonst wird ein ganz normaler vm_cpu_schritt
 * ausgefuehrt. Der Lauf endet vorzeitig, wenn der Befehl HLT/Abschaltung bewirkt oder einer der drei Merker (*s1..*s3) gesetzt ist.
 * Rueckgabe: Zahl der ausgefuehrten Befehle (Ausnahmen zaehlen mit); *stopp = 1, wenn *s1 den Lauf beendet hat (dieser letzte Befehl
 * ist dann schon mitgezaehlt). Dieselbe Reihenfolge der Wirkungen wie bei wiederholtem vm_cpu_schritt. */
uint32_t vm_cpu_laufen(vm_cpu* c, uint32_t max, const int* s1, const int* s2, const int* s3, int* stopp) __attribute__((noinline));
uint32_t vm_cpu_laufen(vm_cpu* c, uint32_t max, const int* s1, const int* s2, const int* s3, int* stopp) {
    volatile uint32_t n = 0;
    *stopp = 0;
    while (n < max) {
        if (c->shutdown) return n;
        if (c->halted || c->int_shadow || c->dr7_akt || (c->eflags & (VMF_TF | VMF_RF)) || (c->irq_pending && (c->eflags & VMF_IF))) {
            vm_cpu_schritt(c); n++;
            if (c->halted || c->shutdown || *s1 || *s2 || *s3) { if (*s1) *stopp = 1; return n; }
            continue;
        }
        if (__builtin_setjmp(c->jb) != 0) {                    /* Ausnahme im Befehl */
            n++;
            vm_exc_zustellen(c);
            if (c->halted || c->shutdown || *s1 || *s2 || *s3) { if (*s1) *stopp = 1; return n; }
            continue;                                         /* naechster Durchlauf setzt jb neu (vm_exc_zustellen hat es verbraucht) */
        }
        while (n < max) {
            if (__builtin_expect(c->halted | c->int_shadow | c->dr7_akt, 0) || (c->eflags & (VMF_TF | VMF_RF)) || (c->irq_pending && (c->eflags & VMF_IF))) break;
            c->eip0 = c->eip; c->esp0 = c->r[VM_ESP]; c->sup = 0;
            if (c->hle_an && c->hle && (!vm_pe(c) || vm_v86(c)) && c->hle(c->ctx, c, c->s[VM_CS].sel, (uint32_t)c->eip)) { n++; if (*s1 || *s2 || *s3) { if (*s1) *stopp = 1; return n; } continue; }
            c->dr6_pend = 0;
            vm_fetch_prep(c);
            vm_exec(c);
            c->fn = 0;
            c->zaehler++; c->tsc++;
            n++;
            if (__builtin_expect(c->dr6_pend != 0, 0)) { c->dr[6] |= c->dr6_pend; c->dr6_pend = 0; if (!c->halted) vm_intr_deliver(c, 1, c->eip); break; }
            if (__builtin_expect(c->halted | c->shutdown, 0) || *s1 || *s2 || *s3) { if (*s1) *stopp = 1; return n; }
        }
    }
    return n;
}
