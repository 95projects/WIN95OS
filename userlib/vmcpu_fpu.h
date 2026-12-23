/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* vmcpu_fpu.h - x87-Koprozessor fuer vmcpu.h (wird von vmcpu_exec.h eingebunden)
 *
 * Die Register sind 80 Bit breit (long double des Hosts = x87). Rechenwerk und Transzendente laufen auf dem
 * x87 des Hosts mit dem Steuerwort des Gastes (Genauigkeit/Rundung), alle Host-Ausnahmen maskiert.
 * Nicht umgesetzt: ungemaskte FPU-Ausnahmen (#MF/IRQ13), Datenzeiger-Verfolgung (FIP/FDP bleiben 0).
 */

#define VM_FSW_C0 0x0100u
#define VM_FSW_C1 0x0200u
#define VM_FSW_C2 0x0400u
#define VM_FSW_C3 0x4000u
#define VM_FSW_CC 0x4700u

static inline int vm_ftop(vm_cpu* c) { return (c->fsw >> 11) & 7; }
static inline void vm_fset_top(vm_cpu* c, int t) { c->fsw = (uint16_t)((c->fsw & ~0x3800u) | (((unsigned)t & 7u) << 11)); }
static inline long double* vm_fst(vm_cpu* c, int i) { return &c->fst[(vm_ftop(c) + i) & 7]; }
static inline int vm_fempty(vm_cpu* c, int i) { return (c->fempty >> ((vm_ftop(c) + i) & 7)) & 1; }

static void vm_finit(vm_cpu* c) {
    c->fcw = 0x037F; c->fsw = 0; c->fempty = 0xFF; c->fip = c->fdp = 0; c->fcs = c->fds = 0; c->fop = 0;
}

static long double vm_fnan(void) { union { uint8_t b[16]; long double d; } u = {{0, 0, 0, 0, 0, 0, 0, 0xC0, 0xFF, 0xFF, 0, 0, 0, 0, 0, 0}}; return u.d; }

static void vm_fstack_err(vm_cpu* c, int over) { c->fsw |= 0x41u; if (over) c->fsw |= VM_FSW_C1; else c->fsw &= ~VM_FSW_C1; }

static void vm_fpush_val(vm_cpu* c, long double v) {
    int t = (vm_ftop(c) - 1) & 7;
    if (!((c->fempty >> t) & 1)) { vm_fstack_err(c, 1); v = vm_fnan(); }
    vm_fset_top(c, t);
    c->fst[t] = v; c->fempty &= (uint8_t)~(1u << t);
}
static void vm_fpop_discard(vm_cpu* c) {
    int t = vm_ftop(c);
    c->fempty |= (uint8_t)(1u << t);
    vm_fset_top(c, (t + 1) & 7);
}
/* ST(i) lesen; leeres Register -> Stapelfehler + Unbestimmt */
static long double vm_fget(vm_cpu* c, int i) {
    if (vm_fempty(c, i)) { vm_fstack_err(c, 0); return vm_fnan(); }
    return *vm_fst(c, i);
}

/* ---- Host-x87 mit Gast-Steuerwort ---- */
static inline uint16_t vm_hcw_set(vm_cpu* c) {
    uint16_t old, cw = (uint16_t)(c->fcw | 0x3Fu);
    __asm__ volatile("fnstcw %0" : "=m"(old));
    __asm__ volatile("fldcw %0" : : "m"(cw));
    return old;
}
static inline void vm_hcw_back(uint16_t old) { __asm__ volatile("fldcw %0" : : "m"(old)); }

static long double vm_frint(vm_cpu* c, long double x) {
    uint16_t o = vm_hcw_set(c);
    __asm__("frndint" : "+t"(x));
    vm_hcw_back(o);
    return x;
}

/* ---- Umwandlungen Speicher <-> long double ---- */
static long double vm_ld_f32(uint32_t b) { union { uint32_t i; float f; } u; u.i = b; return u.f; }
static long double vm_ld_f64(uint32_t lo, uint32_t hi) { union { uint64_t i; double d; } u; u.i = ((uint64_t)hi << 32) | lo; return u.d; }
static long double vm_ld_i(int64_t v) { return (long double)v; }

static uint32_t vm_st_f32(vm_cpu* c, long double x) { uint16_t o = vm_hcw_set(c); union { uint32_t i; float f; } u; u.f = (float)x; vm_hcw_back(o); return u.i; }
static uint64_t vm_st_f64(vm_cpu* c, long double x) { uint16_t o = vm_hcw_set(c); union { uint64_t i; double d; } u; u.d = (double)x; vm_hcw_back(o); return u.i; }

/* nach Ganzzahl runden (Gast-Rundung); ausserhalb des Bereichs: "Ganzzahl unbestimmt" und IE */
static int64_t vm_f2int(vm_cpu* c, long double x, int bits) {
    long double r = vm_frint(c, x);
    long double lim = bits == 16 ? 32768.0L : bits == 32 ? 2147483648.0L : 9223372036854775808.0L;
    if (!(r >= -lim && r < lim)) { c->fsw |= 1u; return bits == 16 ? (int64_t)(int16_t)0x8000 : bits == 32 ? (int64_t)(int32_t)0x80000000 : (int64_t)0x8000000000000000ull; }
    return (int64_t)r;
}

static long double vm_rd80(vm_cpu* c, int sg, uint64_t off) {
    union { uint8_t b[16]; long double d; } u; u.d = 0;
    uint32_t m0 = vm_rd(c, sg, off, 4), m1 = vm_rd(c, sg, off + 4, 4), e = vm_rd(c, sg, off + 8, 2);
    __builtin_memcpy(u.b, &m0, 4); __builtin_memcpy(u.b + 4, &m1, 4); u.b[8] = (uint8_t)e; u.b[9] = (uint8_t)(e >> 8);
    return u.d;
}
static void vm_wr80(vm_cpu* c, int sg, uint64_t off, long double x) {
    union { uint8_t b[16]; long double d; } u; u.d = x;
    uint32_t m0, m1; __builtin_memcpy(&m0, u.b, 4); __builtin_memcpy(&m1, u.b + 4, 4);
    vm_wr(c, sg, off, m0, 4); vm_wr(c, sg, off + 4, m1, 4); vm_wr(c, sg, off + 8, (uint32_t)u.b[8] | ((uint32_t)u.b[9] << 8), 2);
}

/* ---- Vergleich ---- */
static void vm_fcmp_cc(vm_cpu* c, long double a, long double b) {
    uint32_t cc;
    if (a != a || b != b) cc = VM_FSW_C0 | VM_FSW_C2 | VM_FSW_C3;
    else if (a < b) cc = VM_FSW_C0;
    else if (a == b) cc = VM_FSW_C3;
    else cc = 0;
    c->fsw = (uint16_t)((c->fsw & ~VM_FSW_CC) | cc);
}
static void vm_fcmp_eflags(vm_cpu* c, long double a, long double b) {
    uint32_t f = c->eflags & ~(VMF_ZF | VMF_PF | VMF_CF);
    if (a != a || b != b) f |= VMF_ZF | VMF_PF | VMF_CF;
    else if (a < b) f |= VMF_CF;
    else if (a == b) f |= VMF_ZF;
    c->eflags = f;
}

/* ---- Rechenoperation 0..7 (ADD MUL COM COMP SUB SUBR DIV DIVR), a = Ziel, b = Quelle ---- */
static long double vm_farith(vm_cpu* c, int op, long double a, long double b) {
    uint16_t o = vm_hcw_set(c);
    long double r = 0;
    switch (op) {
    case 0: r = a + b; break;
    case 1: r = a * b; break;
    case 4: r = a - b; break;
    case 5: r = b - a; break;
    case 6: if (b == 0 && a == a && a != 0) c->fsw |= 4u; r = a / b; break;
    case 7: if (a == 0 && b == b && b != 0) c->fsw |= 4u; r = b / a; break;
    }
    vm_hcw_back(o);
    return r;
}

/* Status-/Steuerwort-Bild (FSTENV/FNSAVE) */
static uint16_t vm_ftagword(vm_cpu* c) {
    uint16_t w = 0;
    for (int i = 0; i < 8; i++) {
        uint16_t t;
        if ((c->fempty >> i) & 1) t = 3;
        else {
            long double v = c->fst[i];
            if (v == 0) t = 1;
            else if (v != v) t = 2;
            else { union { uint8_t b[16]; long double d; } u; u.d = v; unsigned e = ((unsigned)u.b[9] << 8 | u.b[8]) & 0x7FFF;
                   t = (e == 0 || e == 0x7FFF || !(u.b[7] & 0x80)) ? 2 : 0; }
        }
        w |= (uint16_t)(t << (2 * i));
    }
    return w;
}
static void vm_fwr_env(vm_cpu* c, int sg, uint64_t off, int sz) {
    uint32_t w = (uint32_t)sz;
    vm_wr(c, sg, off, c->fcw, 2);
    vm_wr(c, sg, off + w, c->fsw, 2);
    vm_wr(c, sg, off + 2 * w, vm_ftagword(c), 2);
    if (sz == 4) {
        vm_wr(c, sg, off + 12, c->fip, 4); vm_wr(c, sg, off + 16, (uint32_t)c->fcs | ((uint32_t)(c->fop & 0x7FF) << 16), 4);
        vm_wr(c, sg, off + 20, c->fdp, 4); vm_wr(c, sg, off + 24, c->fds, 4);
    } else {
        vm_wr(c, sg, off + 6, c->fip & 0xFFFF, 2); vm_wr(c, sg, off + 8, c->fcs, 2);
        vm_wr(c, sg, off + 10, c->fdp & 0xFFFF, 2); vm_wr(c, sg, off + 12, c->fds, 2);
    }
}
static void vm_frd_env(vm_cpu* c, int sg, uint64_t off, int sz) {
    uint32_t w = (uint32_t)sz;
    uint32_t cw = vm_rd(c, sg, off, 2), sw = vm_rd(c, sg, off + w, 2), tw = vm_rd(c, sg, off + 2 * w, 2);
    c->fcw = (uint16_t)cw; c->fsw = (uint16_t)sw;
    c->fempty = 0;
    for (int i = 0; i < 8; i++) if (((tw >> (2 * i)) & 3) == 3) c->fempty |= (uint8_t)(1u << i);
}

/* ---- Befehle ---- */
static void vm_fpu(vm_cpu* c, uint8_t op, int sz) {
    vm_ea e;
    if (c->cr0 & 0xC) vm_exc(c, 7, 0, 0);
    vm_modrm(c, &e);
    int reg = e.reg & 7, i = e.rm & 7;
    if (e.ismem) {
        int sg = e.sg; uint64_t off = e.off;
        switch (op) {
        case 0xD8: case 0xDC: case 0xDA: case 0xDE: {          /* Rechenbefehle mit Speicherquelle */
            long double b;
            if (op == 0xD8) b = vm_ld_f32(vm_rd(c, sg, off, 4));
            else if (op == 0xDC) { uint32_t lo = vm_rd(c, sg, off, 4), hi = vm_rd(c, sg, off + 4, 4); b = vm_ld_f64(lo, hi); }
            else if (op == 0xDA) b = vm_ld_i((int32_t)vm_rd(c, sg, off, 4));
            else b = vm_ld_i((int16_t)vm_rd(c, sg, off, 2));
            long double a = vm_fget(c, 0);
            if (reg == 2 || reg == 3) { vm_fcmp_cc(c, a, b); if (reg == 3) vm_fpop_discard(c); return; }
            *vm_fst(c, 0) = vm_farith(c, reg, a, b);
            return; }
        case 0xD9:
            switch (reg) {
            case 0: vm_fpush_val(c, vm_ld_f32(vm_rd(c, sg, off, 4))); return;
            case 2: case 3: { uint32_t v = vm_st_f32(c, vm_fget(c, 0)); vm_wr(c, sg, off, v, 4); if (reg == 3) vm_fpop_discard(c); return; }
            case 4: vm_frd_env(c, sg, off, sz); return;
            case 5: c->fcw = (uint16_t)vm_rd(c, sg, off, 2); return;
            case 6: vm_fwr_env(c, sg, off, sz); c->fcw |= 0x3F; return;
            case 7: vm_wr(c, sg, off, c->fcw, 2); return;
            default: EXC_UD(c);
            }
        case 0xDB:
            switch (reg) {
            case 0: vm_fpush_val(c, vm_ld_i((int32_t)vm_rd(c, sg, off, 4))); return;
            case 1: case 2: case 3: {
                int64_t v = vm_f2int(c, vm_fget(c, 0), 32); vm_wr(c, sg, off, (uint32_t)v, 4);
                if (reg == 3 || reg == 1) vm_fpop_discard(c); return; }
            case 5: vm_fpush_val(c, vm_rd80(c, sg, off)); return;
            case 7: vm_wr80(c, sg, off, vm_fget(c, 0)); vm_fpop_discard(c); return;
            default: EXC_UD(c);
            }
        case 0xDD:
            switch (reg) {
            case 0: { uint32_t lo = vm_rd(c, sg, off, 4), hi = vm_rd(c, sg, off + 4, 4); vm_fpush_val(c, vm_ld_f64(lo, hi)); return; }
            case 1: { int64_t v = vm_f2int(c, vm_fget(c, 0), 64); vm_wr(c, sg, off, (uint32_t)v, 4); vm_wr(c, sg, off + 4, (uint32_t)((uint64_t)v >> 32), 4); vm_fpop_discard(c); return; }
            case 2: case 3: { uint64_t v = vm_st_f64(c, vm_fget(c, 0)); vm_wr(c, sg, off, (uint32_t)v, 4); vm_wr(c, sg, off + 4, (uint32_t)(v >> 32), 4); if (reg == 3) vm_fpop_discard(c); return; }
            case 4: {                                              /* FRSTOR */
                uint32_t envsz = sz == 4 ? 28u : 14u;
                vm_frd_env(c, sg, off, sz);
                for (int k = 0; k < 8; k++) c->fst[(vm_ftop(c) + k) & 7] = vm_rd80(c, sg, off + envsz + (uint32_t)k * 10);
                return; }
            case 6: {                                              /* FNSAVE */
                uint32_t envsz = sz == 4 ? 28u : 14u;
                vm_fwr_env(c, sg, off, sz);
                for (int k = 0; k < 8; k++) vm_wr80(c, sg, off + envsz + (uint32_t)k * 10, c->fst[(vm_ftop(c) + k) & 7]);
                vm_finit(c); return; }
            case 7: vm_wr(c, sg, off, c->fsw, 2); return;
            default: EXC_UD(c);
            }
        case 0xDF:
            switch (reg) {
            case 0: vm_fpush_val(c, vm_ld_i((int16_t)vm_rd(c, sg, off, 2))); return;
            case 1: case 2: case 3: {
                int64_t v = vm_f2int(c, vm_fget(c, 0), 16); vm_wr(c, sg, off, (uint32_t)v & 0xFFFF, 2);
                if (reg == 3 || reg == 1) vm_fpop_discard(c); return; }
            case 4: {                                              /* FBLD */
                long double v = 0, m = 1;
                uint8_t b[10];
                for (int k = 0; k < 10; k++) b[k] = (uint8_t)vm_rd(c, sg, off + (uint32_t)k, 1);
                for (int k = 0; k < 9; k++) { v += (long double)(b[k] & 0xF) * m; m *= 10; v += (long double)(b[k] >> 4) * m; m *= 10; }
                if (b[9] & 0x80) v = -v;
                vm_fpush_val(c, v); return; }
            case 5: { uint32_t lo = vm_rd(c, sg, off, 4), hi = vm_rd(c, sg, off + 4, 4); vm_fpush_val(c, vm_ld_i((int64_t)(((uint64_t)hi << 32) | lo))); return; }
            case 6: {                                              /* FBSTP */
                long double v = vm_frint(c, vm_fget(c, 0)); uint8_t b[10] = {0};
                if (v < 0) { b[9] = 0x80; v = -v; }
                uint64_t n = (uint64_t)v;
                for (int k = 0; k < 9; k++) { b[k] = (uint8_t)(n % 10); n /= 10; b[k] |= (uint8_t)((n % 10) << 4); n /= 10; }
                for (int k = 0; k < 10; k++) vm_wr(c, sg, off + (uint32_t)k, b[k], 1);
                vm_fpop_discard(c); return; }
            case 7: { int64_t v = vm_f2int(c, vm_fget(c, 0), 64); vm_wr(c, sg, off, (uint32_t)v, 4); vm_wr(c, sg, off + 4, (uint32_t)((uint64_t)v >> 32), 4); vm_fpop_discard(c); return; }
            default: EXC_UD(c);
            }
        }
        return;
    }
    /* Registerformen */
    uint8_t m = (uint8_t)(0xC0 | (reg << 3) | i);
    switch (op) {
    case 0xD8: {
        long double a = vm_fget(c, 0), b = vm_fget(c, i);
        if (reg == 2 || reg == 3) { vm_fcmp_cc(c, a, b); if (reg == 3) vm_fpop_discard(c); return; }
        *vm_fst(c, 0) = vm_farith(c, reg, a, b); return; }
    case 0xDC: case 0xDE: {
        if (op == 0xDE && m == 0xD9) { vm_fcmp_cc(c, vm_fget(c, 0), vm_fget(c, 1)); vm_fpop_discard(c); vm_fpop_discard(c); return; }
        if (reg == 2 || reg == 3) EXC_UD(c);
        int ar = reg; if (reg >= 4) ar = reg ^ 1;                  /* SUB/SUBR und DIV/DIVR sind in dieser Form vertauscht */
        long double a = vm_fget(c, i), b = vm_fget(c, 0);
        *vm_fst(c, i) = vm_farith(c, ar, a, b);
        if (op == 0xDE) vm_fpop_discard(c);
        return; }
    case 0xD9:
        if (reg == 0) { vm_fpush_val(c, vm_fget(c, i)); return; }
        if (reg == 1) { long double a = vm_fget(c, 0), b = vm_fget(c, i); *vm_fst(c, 0) = b; *vm_fst(c, i) = a; return; }
        switch (m) {
        case 0xD0: return;
        case 0xE0: *vm_fst(c, 0) = -vm_fget(c, 0); return;
        case 0xE1: { long double v = vm_fget(c, 0); *vm_fst(c, 0) = v < 0 || (v == 0 && __builtin_signbitl(v)) ? -v : v; return; }
        case 0xE4: vm_fcmp_cc(c, vm_fget(c, 0), 0.0L); return;
        case 0xE5: {
            uint32_t cc = 0; long double v = *vm_fst(c, 0);
            if (vm_fempty(c, 0)) cc = VM_FSW_C3 | VM_FSW_C0;
            else {
                union { uint8_t b[16]; long double d; } u; u.d = v;
                unsigned ex = ((unsigned)u.b[9] << 8 | u.b[8]) & 0x7FFF; int sgn = u.b[9] >> 7;
                if (ex == 0x7FFF) cc = (u.b[7] & 0x7F) || u.b[6] || u.b[5] || u.b[4] || u.b[3] || u.b[2] || u.b[1] || u.b[0] ? VM_FSW_C0 : (VM_FSW_C2 | VM_FSW_C0);
                else if (ex == 0) cc = (u.b[7] & 0x80) ? VM_FSW_C2 : VM_FSW_C3 | ((u.b[7] | u.b[6] | u.b[5] | u.b[4] | u.b[3] | u.b[2] | u.b[1] | u.b[0]) ? VM_FSW_C2 : 0);
                else cc = VM_FSW_C2;
                if (sgn) cc |= VM_FSW_C1;
            }
            c->fsw = (uint16_t)((c->fsw & ~VM_FSW_CC) | cc); return; }
        case 0xE8: { long double v; __asm__("fld1" : "=t"(v)); vm_fpush_val(c, v); return; }
        case 0xE9: { long double v; __asm__("fldl2t" : "=t"(v)); vm_fpush_val(c, v); return; }
        case 0xEA: { long double v; __asm__("fldl2e" : "=t"(v)); vm_fpush_val(c, v); return; }
        case 0xEB: { long double v; __asm__("fldpi" : "=t"(v)); vm_fpush_val(c, v); return; }
        case 0xEC: { long double v; __asm__("fldlg2" : "=t"(v)); vm_fpush_val(c, v); return; }
        case 0xED: { long double v; __asm__("fldln2" : "=t"(v)); vm_fpush_val(c, v); return; }
        case 0xEE: vm_fpush_val(c, 0.0L); return;
        case 0xF0: { long double x = vm_fget(c, 0); uint16_t o = vm_hcw_set(c); __asm__("f2xm1" : "+t"(x)); vm_hcw_back(o); *vm_fst(c, 0) = x; return; }
        case 0xF1: case 0xF9: {
            long double x = vm_fget(c, 0), y = vm_fget(c, 1), r; uint16_t o = vm_hcw_set(c);
            if (m == 0xF1) __asm__("fyl2x" : "=t"(r) : "0"(x), "u"(y) : "st(1)"); else __asm__("fyl2xp1" : "=t"(r) : "0"(x), "u"(y) : "st(1)");
            vm_hcw_back(o); vm_fpop_discard(c); *vm_fst(c, 0) = r; return; }
        case 0xF2: { long double x = vm_fget(c, 0), one, tn; uint16_t o = vm_hcw_set(c); __asm__("fptan" : "=t"(one), "=u"(tn) : "0"(x)); vm_hcw_back(o);
                     *vm_fst(c, 0) = tn; vm_fpush_val(c, one); return; }
        case 0xF3: {
            long double x = vm_fget(c, 0), y = vm_fget(c, 1), r; uint16_t o = vm_hcw_set(c);
            __asm__("fpatan" : "=t"(r) : "0"(x), "u"(y) : "st(1)");
            vm_hcw_back(o); vm_fpop_discard(c); *vm_fst(c, 0) = r; return; }
        case 0xF4: { long double x = vm_fget(c, 0), sig, ex; uint16_t o = vm_hcw_set(c); __asm__("fxtract" : "=t"(sig), "=u"(ex) : "0"(x)); vm_hcw_back(o);
                     *vm_fst(c, 0) = ex; vm_fpush_val(c, sig); return; }
        case 0xF5: case 0xF8: {
            long double x = vm_fget(c, 0), y = vm_fget(c, 1); uint16_t o = vm_hcw_set(c), sw;
            if (m == 0xF8) __asm__("fprem; fnstsw %1" : "+t"(x), "=a"(sw) : "u"(y)); else __asm__("fprem1; fnstsw %1" : "+t"(x), "=a"(sw) : "u"(y));
            vm_hcw_back(o); *vm_fst(c, 0) = x;
            c->fsw = (uint16_t)((c->fsw & ~VM_FSW_CC) | (sw & VM_FSW_CC)); return; }
        case 0xF6: vm_fset_top(c, (vm_ftop(c) - 1) & 7); return;
        case 0xF7: vm_fset_top(c, (vm_ftop(c) + 1) & 7); return;
        case 0xFA: { long double x = vm_fget(c, 0); uint16_t o = vm_hcw_set(c); __asm__("fsqrt" : "+t"(x)); vm_hcw_back(o); *vm_fst(c, 0) = x; return; }
        case 0xFB: { long double x = vm_fget(c, 0), s, co; uint16_t o = vm_hcw_set(c); __asm__("fsincos" : "=t"(co), "=u"(s) : "0"(x)); vm_hcw_back(o);
                     *vm_fst(c, 0) = s; vm_fpush_val(c, co); return; }
        case 0xFC: *vm_fst(c, 0) = vm_frint(c, vm_fget(c, 0)); return;
        case 0xFD: { long double x = vm_fget(c, 0), y = vm_fget(c, 1); uint16_t o = vm_hcw_set(c); __asm__("fscale" : "+t"(x) : "u"(y)); vm_hcw_back(o); *vm_fst(c, 0) = x; return; }
        case 0xFE: { long double x = vm_fget(c, 0); uint16_t o = vm_hcw_set(c); __asm__("fsin" : "+t"(x)); vm_hcw_back(o); *vm_fst(c, 0) = x; return; }
        case 0xFF: { long double x = vm_fget(c, 0); uint16_t o = vm_hcw_set(c); __asm__("fcos" : "+t"(x)); vm_hcw_back(o); *vm_fst(c, 0) = x; return; }
        default: EXC_UD(c);
        }
    case 0xDA:
        if (reg <= 3) {                                          /* FCMOVcc (ab Pentium Pro) */
            if (c->gen < 6) EXC_UD(c);
            uint32_t f = c->eflags; int t = reg == 0 ? (f & VMF_CF) : reg == 1 ? (f & VMF_ZF) : reg == 2 ? (f & (VMF_CF | VMF_ZF)) : (f & VMF_PF);
            if (t) *vm_fst(c, 0) = vm_fget(c, i);
            return;
        }
        if (m == 0xE9) { vm_fcmp_cc(c, vm_fget(c, 0), vm_fget(c, 1)); vm_fpop_discard(c); vm_fpop_discard(c); return; }
        EXC_UD(c);
    case 0xDB:
        if (reg <= 3) {
            if (c->gen < 6) EXC_UD(c);
            uint32_t f = c->eflags; int t = reg == 0 ? !(f & VMF_CF) : reg == 1 ? !(f & VMF_ZF) : reg == 2 ? !(f & (VMF_CF | VMF_ZF)) : !(f & VMF_PF);
            if (t) *vm_fst(c, 0) = vm_fget(c, i);
            return;
        }
        if (m == 0xE2) { c->fsw &= 0x7F00; return; }
        if (m == 0xE3) { vm_finit(c); return; }
        if (m == 0xE0 || m == 0xE1 || m == 0xE4) return;       /* FENI/FDISI/FSETPM */
        if (reg == 5 || reg == 6) { if (c->gen < 6) EXC_UD(c); vm_fcmp_eflags(c, vm_fget(c, 0), vm_fget(c, i)); return; }
        EXC_UD(c);
    case 0xDD:
        switch (reg) {
        case 0: c->fempty |= (uint8_t)(1u << ((vm_ftop(c) + i) & 7)); return;
        case 2: *vm_fst(c, i) = vm_fget(c, 0); return;
        case 3: *vm_fst(c, i) = vm_fget(c, 0); vm_fpop_discard(c); return;
        case 4: case 5: vm_fcmp_cc(c, vm_fget(c, 0), vm_fget(c, i)); if (reg == 5) vm_fpop_discard(c); return;
        default: EXC_UD(c);
        }
    case 0xDF:
        if (m == 0xE0) { vm_setreg(c, 0, c->fsw, 2); return; }
        if (reg == 5 || reg == 6) { if (c->gen < 6) EXC_UD(c); vm_fcmp_eflags(c, vm_fget(c, 0), vm_fget(c, i)); vm_fpop_discard(c); return; }
        if (reg == 0) { c->fempty |= (uint8_t)(1u << ((vm_ftop(c) + i) & 7)); vm_fpop_discard(c); return; }
        EXC_UD(c);
    }
}
