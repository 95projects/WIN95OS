/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* vmcpu_sse.h - SSE und SSE2 fuer vmcpu.h (wird von vmcpu_exec.h eingebunden)
 *
 * Gerechnet wird mit den SSE2-Befehlen des Hosts (Intrinsics). Vor jeder Gleitkomma-Operation wird das MXCSR des Hosts auf
 * Rundung/FTZ/DAZ des Gastes gesetzt, alle Host-Ausnahmen maskiert; die Statusbits werden danach in das Gast-MXCSR uebernommen.
 * Nicht umgesetzt: ungemaskte SIMD-Ausnahmen (#XM), MMX (0F 60..7F ohne Praefix), SSE3 und neuer.
 */
#include <emmintrin.h>
#define VM_HAVE_SSE 1

#define XI(c, n) (*(__m128i*)&(c)->xmm[(n) * 2])
#define XF(c, n) (*(__m128*)&(c)->xmm[(n) * 2])
#define XD(c, n) (*(__m128d*)&(c)->xmm[(n) * 2])

enum { MP_NONE = 0, MP_F3 = 1, MP_F2 = 2, MP_66 = 3 };

static inline void vm_sse_chk(vm_cpu* c) {
    if (c->gen < 6 || (c->cr0 & 4) || !(c->cr4 & 0x200)) EXC_UD(c);
    if (c->cr0 & 8) vm_exc(c, 7, 0, 0);
}

/* Quelloperand laden: bytes = 16 / 8 / 4 / 2; align = 16-Byte-Ausrichtung verlangt */
static __m128i vm_xl(vm_cpu* c, vm_ea* e, int bytes, int align) {
    if (!e->ismem) return XI(c, e->rm);
    if (align && (e->off & 15)) EXC_GP(c, 0);
    if (bytes == 16) {
        uint64_t lo = vm_rd(c, e->sg, e->off, 8), hi = vm_rd(c, e->sg, e->off + 8, 8);
        return _mm_set_epi64x((long long)hi, (long long)lo);
    }
    if (bytes == 8) return _mm_cvtsi64_si128((long long)vm_rd(c, e->sg, e->off, 8));
    if (bytes == 4) return _mm_cvtsi32_si128((int)vm_rd(c, e->sg, e->off, 4));
    return _mm_cvtsi32_si128((int)vm_rd(c, e->sg, e->off, 2));
}
static void vm_xs(vm_cpu* c, vm_ea* e, __m128i v, int bytes, int align) {
    if (!e->ismem) { XI(c, e->rm) = v; return; }
    if (align && (e->off & 15)) EXC_GP(c, 0);
    uint64_t lo = (uint64_t)_mm_cvtsi128_si64(v);
    if (bytes == 16) {
        uint64_t hi = (uint64_t)_mm_cvtsi128_si64(_mm_srli_si128(v, 8));
        vm_wr(c, e->sg, e->off, lo, 8); vm_wr(c, e->sg, e->off + 8, hi, 8);
    } else vm_wr(c, e->sg, e->off, lo, bytes);
}

/* Host-MXCSR auf Gast-Rundung stellen / Statusbits uebernehmen */
static inline unsigned vm_csr_on(vm_cpu* c) {
    unsigned old = _mm_getcsr();
    _mm_setcsr((c->mxcsr & 0xE040u) | 0x1F80u);
    return old;
}
static inline void vm_csr_off(vm_cpu* c, unsigned old) {
    c->mxcsr |= _mm_getcsr() & 0x3Fu;
    _mm_setcsr(old);
}

static inline __m128i vm_sh_count(__m128i s) { return s; }

/* ---------------------------------------------------------------- FXSAVE / FXRSTOR */
static void vm_fxsave(vm_cpu* c, vm_ea* e, int w) {
    if (e->off & 15) EXC_GP(c, 0);
    int sg = e->sg; uint64_t o = e->off;
    uint8_t tag = (uint8_t)~c->fempty;
    vm_wr(c, sg, o + 0, c->fcw, 2); vm_wr(c, sg, o + 2, c->fsw, 2); vm_wr(c, sg, o + 4, tag, 1); vm_wr(c, sg, o + 5, 0, 1);
    vm_wr(c, sg, o + 6, c->fop & 0x7FF, 2);
    if (w) { vm_wr(c, sg, o + 8, c->fip, 8); vm_wr(c, sg, o + 16, c->fdp, 8); }
    else { vm_wr(c, sg, o + 8, c->fip, 4); vm_wr(c, sg, o + 12, c->fcs, 2); vm_wr(c, sg, o + 16, c->fdp, 4); vm_wr(c, sg, o + 20, c->fds, 2); }
    vm_wr(c, sg, o + 24, c->mxcsr, 4); vm_wr(c, sg, o + 28, 0xFFFF, 4);
    for (int i = 0; i < 8; i++) { vm_wr80(c, sg, o + 32 + 16u * (uint64_t)i, *vm_fst(c, i)); vm_wr(c, sg, o + 32 + 16u * (uint64_t)i + 10, 0, 2); vm_wr(c, sg, o + 32 + 16u * (uint64_t)i + 12, 0, 4); }
    int nx = c->l64 ? 16 : 8;
    if (c->efer & 0x4000) nx = 0;                      /* FFXSR: in Stufe 0 ohne XMM */
    for (int i = 0; i < nx; i++) { vm_wr(c, sg, o + 160 + 16u * (uint64_t)i, c->xmm[i * 2], 8); vm_wr(c, sg, o + 168 + 16u * (uint64_t)i, c->xmm[i * 2 + 1], 8); }
}
static void vm_fxrstor(vm_cpu* c, vm_ea* e) {
    if (e->off & 15) EXC_GP(c, 0);
    int sg = e->sg; uint64_t o = e->off;
    uint32_t mx = (uint32_t)vm_rd(c, sg, o + 24, 4);
    if (mx & ~0xFFFFu) EXC_GP(c, 0);
    c->fcw = (uint16_t)vm_rd(c, sg, o + 0, 2); c->fsw = (uint16_t)vm_rd(c, sg, o + 2, 2);
    c->fempty = (uint8_t)~vm_rd(c, sg, o + 4, 1); c->fop = (uint16_t)vm_rd(c, sg, o + 6, 2);
    c->mxcsr = mx;
    for (int i = 0; i < 8; i++) *vm_fst(c, i) = vm_rd80(c, sg, o + 32 + 16u * (uint64_t)i);
    int nx = c->l64 ? 16 : 8;
    for (int i = 0; i < nx; i++) { c->xmm[i * 2] = vm_rd(c, sg, o + 160 + 16u * (uint64_t)i, 8); c->xmm[i * 2 + 1] = vm_rd(c, sg, o + 168 + 16u * (uint64_t)i, 8); }
}

/* ---------------------------------------------------------------- Befehle */
#define ASMOP(INS, a, b) __asm__(INS " %1, %0" : "+x"(a) : "x"(b))
#define FPOP4C(INS, OPNAME) \
    switch (mp) { \
    case MP_NONE: { __m128 a_ = XF(c, d), b_ = _mm_castsi128_ps(vm_xl(c, &e, 16, 1)); ASMOP(INS "ps", a_, b_); XF(c, d) = a_; break; } \
    case MP_66:   { __m128d a_ = XD(c, d), b_ = _mm_castsi128_pd(vm_xl(c, &e, 16, 1)); ASMOP(INS "pd", a_, b_); XD(c, d) = a_; break; } \
    case MP_F3:   { __m128 a_ = XF(c, d), b_ = _mm_castsi128_ps(vm_xl(c, &e, 4, 0)); ASMOP(INS "ss", a_, b_); XF(c, d) = a_; break; } \
    default:      { __m128d a_ = XD(c, d), b_ = _mm_castsi128_pd(vm_xl(c, &e, 8, 0)); ASMOP(INS "sd", a_, b_); XD(c, d) = a_; break; } \
    }
#define FPOP4(OPNAME) \
    switch (mp) { \
    case MP_NONE: XF(c, d) = _mm_##OPNAME##_ps(XF(c, d), _mm_castsi128_ps(vm_xl(c, &e, 16, 1))); break; \
    case MP_66:   XD(c, d) = _mm_##OPNAME##_pd(XD(c, d), _mm_castsi128_pd(vm_xl(c, &e, 16, 1))); break; \
    case MP_F3:   XF(c, d) = _mm_##OPNAME##_ss(XF(c, d), _mm_castsi128_ps(vm_xl(c, &e, 4, 0))); break; \
    default:      XD(c, d) = _mm_##OPNAME##_sd(XD(c, d), _mm_castsi128_pd(vm_xl(c, &e, 8, 0))); break; \
    }

#include "vmcpu_sse4.h"
static int vm_op0f_sse(vm_cpu* c, uint8_t op, int sz) {
    int mp = c->rep == 2 ? MP_F2 : c->rep == 1 ? MP_F3 : c->o66 ? MP_66 : MP_NONE;
    vm_ea e; int d;
    if (vm_sse3(c, op, mp)) return 1;
    switch (op) {
    /* ---- Bewegungen ---- */
    case 0x10: case 0x11: {
        vm_sse_chk(c); vm_modrm(c, &e); d = e.reg;
        int st = op == 0x11;
        if (mp == MP_NONE || mp == MP_66) {
            if (st) vm_xs(c, &e, XI(c, d), 16, 0); else XI(c, d) = vm_xl(c, &e, 16, 0);
        } else if (mp == MP_F3) {
            if (st) { if (e.ismem) vm_xs(c, &e, XI(c, d), 4, 0); else XI(c, e.rm) = _mm_castps_si128(_mm_move_ss(XF(c, e.rm), XF(c, d))); }
            else if (e.ismem) XI(c, d) = vm_xl(c, &e, 4, 0); else XF(c, d) = _mm_move_ss(XF(c, d), XF(c, e.rm));
        } else {
            if (st) { if (e.ismem) vm_xs(c, &e, XI(c, d), 8, 0); else XI(c, e.rm) = _mm_castpd_si128(_mm_move_sd(XD(c, e.rm), XD(c, d))); }
            else if (e.ismem) XI(c, d) = vm_xl(c, &e, 8, 0); else XD(c, d) = _mm_move_sd(XD(c, d), XD(c, e.rm));
        }
        return 1; }
    case 0x12: case 0x13: case 0x16: case 0x17: {
        if (mp != MP_NONE && mp != MP_66) return 0;
        vm_sse_chk(c); vm_modrm(c, &e); d = e.reg;
        int hi = op >= 0x16, st = op & 1;
        if (st) {
            if (!e.ismem) EXC_UD(c);
            uint64_t v = hi ? c->xmm[d * 2 + 1] : c->xmm[d * 2];
            vm_wr(c, e.sg, e.off, v, 8);
        } else if (e.ismem) {
            c->xmm[d * 2 + (hi ? 1 : 0)] = vm_rd(c, e.sg, e.off, 8);
        } else {
            if (mp != MP_NONE) EXC_UD(c);
            if (hi) c->xmm[d * 2 + 1] = c->xmm[e.rm * 2];            /* MOVLHPS */
            else c->xmm[d * 2] = c->xmm[e.rm * 2 + 1];               /* MOVHLPS */
        }
        return 1; }
    case 0x14: case 0x15: {
        if (mp != MP_NONE && mp != MP_66) return 0;
        vm_sse_chk(c); vm_modrm(c, &e); d = e.reg;
        __m128i s = vm_xl(c, &e, 16, 1);
        if (mp == MP_NONE) XF(c, d) = op == 0x14 ? _mm_unpacklo_ps(XF(c, d), _mm_castsi128_ps(s)) : _mm_unpackhi_ps(XF(c, d), _mm_castsi128_ps(s));
        else XD(c, d) = op == 0x14 ? _mm_unpacklo_pd(XD(c, d), _mm_castsi128_pd(s)) : _mm_unpackhi_pd(XD(c, d), _mm_castsi128_pd(s));
        return 1; }
    case 0x28: case 0x29: {
        if (mp != MP_NONE && mp != MP_66) return 0;
        vm_sse_chk(c); vm_modrm(c, &e); d = e.reg;
        if (op == 0x29) vm_xs(c, &e, XI(c, d), 16, 1); else XI(c, d) = vm_xl(c, &e, 16, 1);
        return 1; }
    case 0x2B: {
        if (mp != MP_NONE && mp != MP_66) return 0;
        vm_sse_chk(c); vm_modrm(c, &e); if (!e.ismem) EXC_UD(c); d = e.reg;
        vm_xs(c, &e, XI(c, d), 16, 1); return 1; }
    case 0xC3: {                                                  /* MOVNTI */
        vm_modrm(c, &e); if (!e.ismem) EXC_UD(c);
        vm_wr(c, e.sg, e.off, vm_getreg(c, e.reg, sz == 8 ? 8 : 4), sz == 8 ? 8 : 4); return 1; }
    case 0xE7: {
        if (mp != MP_66) return 0;
        vm_sse_chk(c); vm_modrm(c, &e); if (!e.ismem) EXC_UD(c); d = e.reg;
        vm_xs(c, &e, XI(c, d), 16, 1); return 1; }
    case 0xF0: {
        if (mp != MP_F2) return 0;
        vm_sse_chk(c); vm_modrm(c, &e); if (!e.ismem) EXC_UD(c);
        XI(c, e.reg) = vm_xl(c, &e, 16, 0); return 1; }
    case 0x6E: {
        if (mp != MP_66) return 0;
        vm_sse_chk(c); vm_modrm(c, &e);
        uint64_t v = vm_ea_get(c, &e, sz == 8 ? 8 : 4);
        XI(c, e.reg) = _mm_cvtsi64_si128((long long)v); return 1; }
    case 0x7E: {
        vm_sse_chk(c); vm_modrm(c, &e);
        if (mp == MP_F3) { XI(c, e.reg) = _mm_cvtsi64_si128(_mm_cvtsi128_si64(vm_xl(c, &e, 8, 0))); return 1; }
        if (mp != MP_66) return 0;
        uint64_t v = (uint64_t)_mm_cvtsi128_si64(XI(c, e.reg));
        if (sz == 8) vm_ea_put(c, &e, v, 8); else vm_ea_put(c, &e, (uint32_t)v, 4);
        return 1; }
    case 0xD6: {
        if (mp != MP_66) return 0;
        vm_sse_chk(c); vm_modrm(c, &e);
        __m128i v = _mm_cvtsi64_si128(_mm_cvtsi128_si64(XI(c, e.reg)));
        if (e.ismem) vm_xs(c, &e, v, 8, 0); else XI(c, e.rm) = v;
        return 1; }
    case 0x6F: case 0x7F: {
        if (mp != MP_66 && mp != MP_F3) return 0;
        vm_sse_chk(c); vm_modrm(c, &e); d = e.reg;
        int al = mp == MP_66;
        if (op == 0x7F) vm_xs(c, &e, XI(c, d), 16, al); else XI(c, d) = vm_xl(c, &e, 16, al);
        return 1; }
    case 0xD7: {
        if (mp != MP_66) return 0;
        vm_sse_chk(c); vm_modrm(c, &e); if (e.ismem) EXC_UD(c);
        vm_setreg(c, e.reg, (uint32_t)_mm_movemask_epi8(XI(c, e.rm)), 4); return 1; }
    case 0x50: {
        if (mp != MP_NONE && mp != MP_66) return 0;
        vm_sse_chk(c); vm_modrm(c, &e); if (e.ismem) EXC_UD(c);
        uint32_t m = mp == MP_NONE ? (uint32_t)_mm_movemask_ps(XF(c, e.rm)) : (uint32_t)_mm_movemask_pd(XD(c, e.rm));
        vm_setreg(c, e.reg, m, 4); return 1; }
    case 0xC4: {
        if (mp != MP_66) return 0;
        vm_sse_chk(c); vm_modrm_i(c, &e, 1);
        uint32_t v = e.ismem ? (uint32_t)vm_rd(c, e.sg, e.off, 2) : (uint32_t)(c->r[e.rm] & 0xFFFF);
        unsigned i = FETCH8(c) & 7;
        uint16_t* w = (uint16_t*)&c->xmm[e.reg * 2]; w[i] = (uint16_t)v; return 1; }
    case 0xC5: {
        if (mp != MP_66) return 0;
        vm_sse_chk(c); vm_modrm_i(c, &e, 1); if (e.ismem) EXC_UD(c);
        unsigned i = FETCH8(c) & 7;
        uint16_t* w = (uint16_t*)&c->xmm[e.rm * 2]; vm_setreg(c, e.reg, w[i], 4); return 1; }
    /* ---- Umwandlungen ---- */
    case 0x2A: {
        if (mp != MP_F3 && mp != MP_F2) return 0;
        vm_sse_chk(c); vm_modrm(c, &e); d = e.reg;
        int64_t v = sz == 8 ? (int64_t)vm_ea_get(c, &e, 8) : (int64_t)(int32_t)vm_ea_get(c, &e, 4);
        unsigned o = vm_csr_on(c);
        if (mp == MP_F3) XF(c, d) = _mm_cvtsi64_ss(XF(c, d), (long long)v); else XD(c, d) = _mm_cvtsi64_sd(XD(c, d), (long long)v);
        vm_csr_off(c, o); return 1; }
    case 0x2C: case 0x2D: {
        if (mp != MP_F3 && mp != MP_F2) return 0;
        vm_sse_chk(c); vm_modrm(c, &e);
        __m128i s = vm_xl(c, &e, mp == MP_F3 ? 4 : 8, 0);
        unsigned o = vm_csr_on(c); long long r = 0;
        int w = sz == 8;
        __m128 xs = _mm_castsi128_ps(s); __m128d xd = _mm_castsi128_pd(s);
        if (mp == MP_F3) {
            if (op == 0x2C) { if (w) __asm__ volatile("cvttss2si %1, %0" : "=r"(r) : "x"(xs)); else { int v; __asm__ volatile("cvttss2si %1, %0" : "=r"(v) : "x"(xs)); r = (uint32_t)v; } }
            else { if (w) __asm__ volatile("cvtss2si %1, %0" : "=r"(r) : "x"(xs)); else { int v; __asm__ volatile("cvtss2si %1, %0" : "=r"(v) : "x"(xs)); r = (uint32_t)v; } }
        } else {
            if (op == 0x2C) { if (w) __asm__ volatile("cvttsd2si %1, %0" : "=r"(r) : "x"(xd)); else { int v; __asm__ volatile("cvttsd2si %1, %0" : "=r"(v) : "x"(xd)); r = (uint32_t)v; } }
            else { if (w) __asm__ volatile("cvtsd2si %1, %0" : "=r"(r) : "x"(xd)); else { int v; __asm__ volatile("cvtsd2si %1, %0" : "=r"(v) : "x"(xd)); r = (uint32_t)v; } }
        }
        vm_csr_off(c, o);
        vm_setreg(c, e.reg, (uint64_t)r, w ? 8 : 4); return 1; }
    case 0x2E: case 0x2F: {
        if (mp != MP_NONE && mp != MP_66) return 0;
        vm_sse_chk(c); vm_modrm(c, &e); d = e.reg;
        __m128i s = vm_xl(c, &e, mp == MP_66 ? 8 : 4, 0);
        unsigned o = vm_csr_on(c);
        uint64_t hf;
        __m128 fa = XF(c, d), fb = _mm_castsi128_ps(s); __m128d da = XD(c, d), db = _mm_castsi128_pd(s);
        if (mp == MP_66) { if (op == 0x2F) __asm__ volatile("comisd %2, %1\n\tpushfq\n\tpop %0" : "=r"(hf) : "x"(da), "x"(db) : "cc"); else __asm__ volatile("ucomisd %2, %1\n\tpushfq\n\tpop %0" : "=r"(hf) : "x"(da), "x"(db) : "cc"); }
        else { if (op == 0x2F) __asm__ volatile("comiss %2, %1\n\tpushfq\n\tpop %0" : "=r"(hf) : "x"(fa), "x"(fb) : "cc"); else __asm__ volatile("ucomiss %2, %1\n\tpushfq\n\tpop %0" : "=r"(hf) : "x"(fa), "x"(fb) : "cc"); }
        vm_csr_off(c, o);
        uint32_t f = c->eflags & ~(VMF_OF | VMF_SF | VMF_AF | VMF_ZF | VMF_PF | VMF_CF);
        f |= (uint32_t)hf & (VMF_ZF | VMF_PF | VMF_CF);
        c->eflags = f; return 1; }
    case 0x5A: {
        vm_sse_chk(c); vm_modrm(c, &e); d = e.reg;
        unsigned o = vm_csr_on(c);
        switch (mp) {
        case MP_NONE: XD(c, d) = _mm_cvtps_pd(_mm_castsi128_ps(vm_xl(c, &e, 8, 0))); break;
        case MP_66:   XF(c, d) = _mm_cvtpd_ps(_mm_castsi128_pd(vm_xl(c, &e, 16, 1))); break;
        case MP_F3:   XD(c, d) = _mm_cvtss_sd(XD(c, d), _mm_castsi128_ps(vm_xl(c, &e, 4, 0))); break;
        default:      XF(c, d) = _mm_cvtsd_ss(XF(c, d), _mm_castsi128_pd(vm_xl(c, &e, 8, 0))); break;
        }
        vm_csr_off(c, o); return 1; }
    case 0x5B: {
        vm_sse_chk(c); vm_modrm(c, &e); d = e.reg;
        unsigned o = vm_csr_on(c);
        __m128i s = vm_xl(c, &e, 16, 1);
        switch (mp) {
        case MP_NONE: XF(c, d) = _mm_cvtepi32_ps(s); break;
        case MP_66:   XI(c, d) = _mm_cvtps_epi32(_mm_castsi128_ps(s)); break;
        case MP_F3:   XI(c, d) = _mm_cvttps_epi32(_mm_castsi128_ps(s)); break;
        default: vm_csr_off(c, o); return 0;
        }
        vm_csr_off(c, o); return 1; }
    case 0xE6: {
        if (mp == MP_NONE) return 0;
        vm_sse_chk(c); vm_modrm(c, &e); d = e.reg;
        unsigned o = vm_csr_on(c);
        if (mp == MP_F3) XD(c, d) = _mm_cvtepi32_pd(vm_xl(c, &e, 8, 0));
        else if (mp == MP_66) XI(c, d) = _mm_cvttpd_epi32(_mm_castsi128_pd(vm_xl(c, &e, 16, 1)));
        else XI(c, d) = _mm_cvtpd_epi32(_mm_castsi128_pd(vm_xl(c, &e, 16, 1)));
        vm_csr_off(c, o); return 1; }
    /* ---- Gleitkomma-Rechnung ---- */
    case 0x51: case 0x58: case 0x59: case 0x5C: case 0x5D: case 0x5E: case 0x5F: {
        vm_sse_chk(c); vm_modrm(c, &e); d = e.reg;
        unsigned o = vm_csr_on(c);
        switch (op) {
        case 0x58: FPOP4C("add", add) break;
        case 0x59: FPOP4C("mul", mul) break;
        case 0x5C: FPOP4(sub) break;
        case 0x5D: FPOP4(min) break;
        case 0x5E: FPOP4(div) break;
        case 0x5F: FPOP4(max) break;
        default:
            switch (mp) {
            case MP_NONE: XF(c, d) = _mm_sqrt_ps(_mm_castsi128_ps(vm_xl(c, &e, 16, 1))); break;
            case MP_66:   XD(c, d) = _mm_sqrt_pd(_mm_castsi128_pd(vm_xl(c, &e, 16, 1))); break;
            case MP_F3:   XF(c, d) = _mm_move_ss(XF(c, d), _mm_sqrt_ss(_mm_castsi128_ps(vm_xl(c, &e, 4, 0)))); break;
            default:      XD(c, d) = _mm_sqrt_sd(XD(c, d), _mm_castsi128_pd(vm_xl(c, &e, 8, 0))); break;
            }
        }
        vm_csr_off(c, o); return 1; }
    case 0x52: case 0x53: {
        if (mp != MP_NONE && mp != MP_F3) return 0;
        vm_sse_chk(c); vm_modrm(c, &e); d = e.reg;
        if (mp == MP_NONE) { __m128 s = _mm_castsi128_ps(vm_xl(c, &e, 16, 1)); XF(c, d) = op == 0x52 ? _mm_rsqrt_ps(s) : _mm_rcp_ps(s); }
        else { __m128 s = _mm_castsi128_ps(vm_xl(c, &e, 4, 0)); XF(c, d) = _mm_move_ss(XF(c, d), op == 0x52 ? _mm_rsqrt_ss(s) : _mm_rcp_ss(s)); }
        return 1; }
    case 0x54: case 0x55: case 0x56: case 0x57: {
        if (mp != MP_NONE && mp != MP_66) return 0;
        vm_sse_chk(c); vm_modrm(c, &e); d = e.reg;
        __m128i s = vm_xl(c, &e, 16, 1), a = XI(c, d);
        XI(c, d) = op == 0x54 ? _mm_and_si128(a, s) : op == 0x55 ? _mm_andnot_si128(a, s) : op == 0x56 ? _mm_or_si128(a, s) : _mm_xor_si128(a, s);
        return 1; }
    case 0xC2: {
        vm_sse_chk(c); vm_modrm_i(c, &e, 1); d = e.reg;
        int bytes = mp == MP_F3 ? 4 : mp == MP_F2 ? 8 : 16;
        __m128i s = vm_xl(c, &e, bytes, bytes == 16);
        unsigned p = FETCH8(c);
        if (p > 7) EXC_UD(c);
        unsigned o = vm_csr_on(c);
        __m128 fa = XF(c, d), fb = _mm_castsi128_ps(s); __m128d da = XD(c, d), db = _mm_castsi128_pd(s);
        switch (mp) {
        case MP_NONE: switch (p) { case 0: fa = _mm_cmpeq_ps(fa, fb); break; case 1: fa = _mm_cmplt_ps(fa, fb); break; case 2: fa = _mm_cmple_ps(fa, fb); break; case 3: fa = _mm_cmpunord_ps(fa, fb); break;
            case 4: fa = _mm_cmpneq_ps(fa, fb); break; case 5: fa = _mm_cmpnlt_ps(fa, fb); break; case 6: fa = _mm_cmpnle_ps(fa, fb); break; default: fa = _mm_cmpord_ps(fa, fb); break; } XF(c, d) = fa; break;
        case MP_F3: switch (p) { case 0: fa = _mm_cmpeq_ss(fa, fb); break; case 1: fa = _mm_cmplt_ss(fa, fb); break; case 2: fa = _mm_cmple_ss(fa, fb); break; case 3: fa = _mm_cmpunord_ss(fa, fb); break;
            case 4: fa = _mm_cmpneq_ss(fa, fb); break; case 5: fa = _mm_cmpnlt_ss(fa, fb); break; case 6: fa = _mm_cmpnle_ss(fa, fb); break; default: fa = _mm_cmpord_ss(fa, fb); break; } XF(c, d) = fa; break;
        case MP_66: switch (p) { case 0: da = _mm_cmpeq_pd(da, db); break; case 1: da = _mm_cmplt_pd(da, db); break; case 2: da = _mm_cmple_pd(da, db); break; case 3: da = _mm_cmpunord_pd(da, db); break;
            case 4: da = _mm_cmpneq_pd(da, db); break; case 5: da = _mm_cmpnlt_pd(da, db); break; case 6: da = _mm_cmpnle_pd(da, db); break; default: da = _mm_cmpord_pd(da, db); break; } XD(c, d) = da; break;
        default: switch (p) { case 0: da = _mm_cmpeq_sd(da, db); break; case 1: da = _mm_cmplt_sd(da, db); break; case 2: da = _mm_cmple_sd(da, db); break; case 3: da = _mm_cmpunord_sd(da, db); break;
            case 4: da = _mm_cmpneq_sd(da, db); break; case 5: da = _mm_cmpnlt_sd(da, db); break; case 6: da = _mm_cmpnle_sd(da, db); break; default: da = _mm_cmpord_sd(da, db); break; } XD(c, d) = da; break;
        }
        vm_csr_off(c, o); return 1; }
    case 0xC6: {
        if (mp != MP_NONE && mp != MP_66) return 0;
        vm_sse_chk(c); vm_modrm_i(c, &e, 1); d = e.reg;
        __m128i s = vm_xl(c, &e, 16, 1);
        unsigned im = FETCH8(c);
        if (mp == MP_NONE) {
            const float* a = (const float*)&c->xmm[d * 2]; float b[4]; __builtin_memcpy(b, &s, 16);
            float r[4] = { a[im & 3], a[(im >> 2) & 3], b[(im >> 4) & 3], b[(im >> 6) & 3] };
            __builtin_memcpy(&c->xmm[d * 2], r, 16);
        } else {
            uint64_t a0 = c->xmm[d * 2 + (im & 1)]; uint64_t b[2]; __builtin_memcpy(b, &s, 16);
            c->xmm[d * 2] = a0; c->xmm[d * 2 + 1] = b[(im >> 1) & 1];
        }
        return 1; }
    case 0x70: {
        if (mp == MP_NONE) return 0;
        vm_sse_chk(c); vm_modrm_i(c, &e, 1); d = e.reg;
        __m128i s = vm_xl(c, &e, 16, 1);
        unsigned im = FETCH8(c);
        uint32_t w[4]; uint16_t h[8]; __builtin_memcpy(w, &s, 16); __builtin_memcpy(h, &s, 16);
        if (mp == MP_66) { uint32_t r[4] = { w[im & 3], w[(im >> 2) & 3], w[(im >> 4) & 3], w[(im >> 6) & 3] }; __builtin_memcpy(&c->xmm[d * 2], r, 16); }
        else if (mp == MP_F2) { uint16_t r[8] = { h[im & 3], h[(im >> 2) & 3], h[(im >> 4) & 3], h[(im >> 6) & 3], h[4], h[5], h[6], h[7] }; __builtin_memcpy(&c->xmm[d * 2], r, 16); }
        else { uint16_t r[8] = { h[0], h[1], h[2], h[3], h[4 + (im & 3)], h[4 + ((im >> 2) & 3)], h[4 + ((im >> 4) & 3)], h[4 + ((im >> 6) & 3)] }; __builtin_memcpy(&c->xmm[d * 2], r, 16); }
        return 1; }
    case 0x71: case 0x72: case 0x73: {
        if (mp != MP_66) return 0;
        vm_sse_chk(c); vm_modrm_i(c, &e, 1); if (e.ismem) EXC_UD(c);
        unsigned im = FETCH8(c); int r = e.reg & 7; d = e.rm;
        __m128i v = XI(c, d), cnt = _mm_cvtsi32_si128((int)im);
        if (op == 0x71) { if (r == 2) v = _mm_srl_epi16(v, cnt); else if (r == 4) v = _mm_sra_epi16(v, cnt); else if (r == 6) v = _mm_sll_epi16(v, cnt); else EXC_UD(c); }
        else if (op == 0x72) { if (r == 2) v = _mm_srl_epi32(v, cnt); else if (r == 4) v = _mm_sra_epi32(v, cnt); else if (r == 6) v = _mm_sll_epi32(v, cnt); else EXC_UD(c); }
        else {
            if (r == 2) v = _mm_srl_epi64(v, cnt); else if (r == 6) v = _mm_sll_epi64(v, cnt);
            else if (r == 3 || r == 7) {
                uint8_t b[16], o[16]; __builtin_memcpy(b, &v, 16); unsigned n = im > 16 ? 16 : im;
                for (int i = 0; i < 16; i++) { int s = r == 3 ? i + (int)n : i - (int)n; o[i] = (s >= 0 && s < 16) ? b[s] : 0; }
                __builtin_memcpy(&v, o, 16);
            } else EXC_UD(c);
        }
        XI(c, d) = v; return 1; }
    case 0xAE: {
        vm_modrm(c, &e);
        int sub = e.reg & 7;
        if (!e.ismem) { if (sub >= 5) return 1; EXC_UD(c); }      /* LFENCE / MFENCE / SFENCE */
        if (sub == 7) return 1;                                  /* CLFLUSH */
        if (c->gen < 6 || (c->cr0 & 4) || !(c->cr4 & 0x200)) EXC_UD(c);
        if (c->cr0 & 8) vm_exc(c, 7, 0, 0);
        if (sub == 0) { vm_fxsave(c, &e, sz == 8); return 1; }
        if (sub == 1) { vm_fxrstor(c, &e); return 1; }
        if (sub == 2) { uint32_t v = (uint32_t)vm_rd(c, e.sg, e.off, 4); if (v & ~0xFFFFu) EXC_GP(c, 0); c->mxcsr = v; return 1; }
        if (sub == 3) { vm_wr(c, e.sg, e.off, c->mxcsr, 4); return 1; }
        EXC_UD(c); }
    default: break;
    }
    /* ---- 66-Praefix: Ganzzahl-Befehle auf XMM ---- */
    if (mp != MP_66) return 0;
    switch (op) {
    case 0x60: case 0x61: case 0x62: case 0x63: case 0x64: case 0x65: case 0x66: case 0x67:
    case 0x68: case 0x69: case 0x6A: case 0x6B: case 0x6C: case 0x6D: case 0x74: case 0x75: case 0x76:
    case 0xD1: case 0xD2: case 0xD3: case 0xD4: case 0xD5: case 0xD8: case 0xD9: case 0xDA: case 0xDB: case 0xDC: case 0xDD: case 0xDE: case 0xDF:
    case 0xE0: case 0xE1: case 0xE2: case 0xE3: case 0xE4: case 0xE5: case 0xE8: case 0xE9: case 0xEA: case 0xEB: case 0xEC: case 0xED: case 0xEE: case 0xEF:
    case 0xF1: case 0xF2: case 0xF3: case 0xF4: case 0xF5: case 0xF6: case 0xF8: case 0xF9: case 0xFA: case 0xFB: case 0xFC: case 0xFD: case 0xFE: {
        vm_sse_chk(c); vm_modrm(c, &e); d = e.reg;
        __m128i s = vm_xl(c, &e, 16, 1), a = XI(c, d), r;
        switch (op) {
        case 0x60: r = _mm_unpacklo_epi8(a, s); break;   case 0x61: r = _mm_unpacklo_epi16(a, s); break;
        case 0x62: r = _mm_unpacklo_epi32(a, s); break;  case 0x63: r = _mm_packs_epi16(a, s); break;
        case 0x64: r = _mm_cmpgt_epi8(a, s); break;      case 0x65: r = _mm_cmpgt_epi16(a, s); break;
        case 0x66: r = _mm_cmpgt_epi32(a, s); break;     case 0x67: r = _mm_packus_epi16(a, s); break;
        case 0x68: r = _mm_unpackhi_epi8(a, s); break;   case 0x69: r = _mm_unpackhi_epi16(a, s); break;
        case 0x6A: r = _mm_unpackhi_epi32(a, s); break;  case 0x6B: r = _mm_packs_epi32(a, s); break;
        case 0x6C: r = _mm_unpacklo_epi64(a, s); break;  case 0x6D: r = _mm_unpackhi_epi64(a, s); break;
        case 0x74: r = _mm_cmpeq_epi8(a, s); break;      case 0x75: r = _mm_cmpeq_epi16(a, s); break;
        case 0x76: r = _mm_cmpeq_epi32(a, s); break;
        case 0xD1: r = _mm_srl_epi16(a, s); break;       case 0xD2: r = _mm_srl_epi32(a, s); break;
        case 0xD3: r = _mm_srl_epi64(a, s); break;       case 0xD4: r = _mm_add_epi64(a, s); break;
        case 0xD5: r = _mm_mullo_epi16(a, s); break;     case 0xD8: r = _mm_subs_epu8(a, s); break;
        case 0xD9: r = _mm_subs_epu16(a, s); break;      case 0xDA: r = _mm_min_epu8(a, s); break;
        case 0xDB: r = _mm_and_si128(a, s); break;       case 0xDC: r = _mm_adds_epu8(a, s); break;
        case 0xDD: r = _mm_adds_epu16(a, s); break;      case 0xDE: r = _mm_max_epu8(a, s); break;
        case 0xDF: r = _mm_andnot_si128(a, s); break;   case 0xE0: r = _mm_avg_epu8(a, s); break;
        case 0xE1: r = _mm_sra_epi16(a, s); break;       case 0xE2: r = _mm_sra_epi32(a, s); break;
        case 0xE3: r = _mm_avg_epu16(a, s); break;       case 0xE4: r = _mm_mulhi_epu16(a, s); break;
        case 0xE5: r = _mm_mulhi_epi16(a, s); break;     case 0xE8: r = _mm_subs_epi8(a, s); break;
        case 0xE9: r = _mm_subs_epi16(a, s); break;      case 0xEA: r = _mm_min_epi16(a, s); break;
        case 0xEB: r = _mm_or_si128(a, s); break;        case 0xEC: r = _mm_adds_epi8(a, s); break;
        case 0xED: r = _mm_adds_epi16(a, s); break;      case 0xEE: r = _mm_max_epi16(a, s); break;
        case 0xEF: r = _mm_xor_si128(a, s); break;
        case 0xF1: r = _mm_sll_epi16(a, s); break;       case 0xF2: r = _mm_sll_epi32(a, s); break;
        case 0xF3: r = _mm_sll_epi64(a, s); break;       case 0xF4: r = _mm_mul_epu32(a, s); break;
        case 0xF5: r = _mm_madd_epi16(a, s); break;      case 0xF6: r = _mm_sad_epu8(a, s); break;
        case 0xF8: r = _mm_sub_epi8(a, s); break;        case 0xF9: r = _mm_sub_epi16(a, s); break;
        case 0xFA: r = _mm_sub_epi32(a, s); break;       case 0xFB: r = _mm_sub_epi64(a, s); break;
        case 0xFC: r = _mm_add_epi8(a, s); break;        case 0xFD: r = _mm_add_epi16(a, s); break;
        default: r = _mm_add_epi32(a, s); break;
        }
        XI(c, d) = r; return 1; }
    default: return 0;
    }
}
