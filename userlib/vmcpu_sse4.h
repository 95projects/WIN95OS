/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* vmcpu_sse4.h - SSE3, SSSE3, SSE4.1, SSE4.2, PCLMULQDQ, MOVBE, CRC32 fuer vmcpu.h (von vmcpu_sse.h eingebunden)
 *
 * Alles in reinem C (kein Host-SSE4 noetig), damit der Interpreter auf jedem x86-64-Rechner laeuft und gegen den echten
 * Prozessor geprueft werden kann (tools/vmcpu_diff.c). MMX-Formen (ohne 66-Praefix) gibt es nicht: #UD.
 */
typedef union { uint8_t b[16]; int8_t sb[16]; uint16_t w[8]; int16_t sw[8]; uint32_t d[4]; int32_t sd[4]; uint64_t q[2]; int64_t sq[2]; float f[4]; double df[2]; } vm_x16;

static inline void vm_x_load(vm_cpu* c, vm_ea* e, vm_x16* o, int bytes, int align) {
    __m128i v = vm_xl(c, e, bytes, align); __builtin_memcpy(o, &v, 16);
}
static inline void vm_x_put(vm_cpu* c, int n, const vm_x16* v) { __builtin_memcpy(&c->xmm[n * 2], v, 16); }
static inline void vm_x_get(vm_cpu* c, int n, vm_x16* v) { __builtin_memcpy(v, &c->xmm[n * 2], 16); }
/* Gleitkomma mit fester Operandenreihenfolge (NaN-Auswahl wie die Hardware) */
#define VM_FOP(NAME, T, INS) static inline T NAME(T a, T b) { __asm__(INS " %1, %0" : "+x"(a) : "x"(b)); return a; }
VM_FOP(vm_fadd, float, "addss") VM_FOP(vm_fsub, float, "subss") VM_FOP(vm_fmul, float, "mulss")
VM_FOP(vm_dadd, double, "addsd") VM_FOP(vm_dsub, double, "subsd") VM_FOP(vm_dmul, double, "mulsd")
static int vm_rnd_ie, vm_rnd_daz;
static inline int16_t vm_sat16(int32_t v) { return v > 32767 ? 32767 : v < -32768 ? -32768 : (int16_t)v; }

/* ---------------------------------------------------------------- SSE3 */
static int vm_sse3(vm_cpu* c, uint8_t op, int mp) {
    vm_ea e; vm_x16 a, s, r;
    switch (op) {
    case 0x7C: case 0x7D: case 0xD0: {
        if (mp != MP_66 && mp != MP_F2) return 0;
        vm_sse_chk(c); vm_modrm(c, &e); vm_x_get(c, e.reg, &a); vm_x_load(c, &e, &s, 16, 1);
        unsigned o = vm_csr_on(c);
        if (mp == MP_F2) {
            if (op == 0x7C) { r.f[0] = vm_fadd(a.f[0], a.f[1]); r.f[1] = vm_fadd(a.f[2], a.f[3]); r.f[2] = vm_fadd(s.f[0], s.f[1]); r.f[3] = vm_fadd(s.f[2], s.f[3]); }
            else if (op == 0x7D) { r.f[0] = vm_fsub(a.f[0], a.f[1]); r.f[1] = vm_fsub(a.f[2], a.f[3]); r.f[2] = vm_fsub(s.f[0], s.f[1]); r.f[3] = vm_fsub(s.f[2], s.f[3]); }
            else { r.f[0] = vm_fsub(a.f[0], s.f[0]); r.f[1] = vm_fadd(a.f[1], s.f[1]); r.f[2] = vm_fsub(a.f[2], s.f[2]); r.f[3] = vm_fadd(a.f[3], s.f[3]); }
        } else {
            if (op == 0x7C) { r.df[0] = vm_dadd(a.df[0], a.df[1]); r.df[1] = vm_dadd(s.df[0], s.df[1]); }
            else if (op == 0x7D) { r.df[0] = vm_dsub(a.df[0], a.df[1]); r.df[1] = vm_dsub(s.df[0], s.df[1]); }
            else { r.df[0] = vm_dsub(a.df[0], s.df[0]); r.df[1] = vm_dadd(a.df[1], s.df[1]); }
        }
        vm_csr_off(c, o); vm_x_put(c, e.reg, &r); return 1; }
    case 0xF0:
        if (mp != MP_F2) return 0;
        vm_sse_chk(c); vm_modrm(c, &e); if (!e.ismem) EXC_UD(c);
        XI(c, e.reg) = vm_xl(c, &e, 16, 0); return 1;
    case 0x12: case 0x16:
        if (mp != MP_F3 && !(mp == MP_F2 && op == 0x12)) return 0;
        vm_sse_chk(c); vm_modrm(c, &e);
        if (mp == MP_F2) { uint64_t v = e.ismem ? vm_rd(c, e.sg, e.off, 8) : c->xmm[e.rm * 2]; c->xmm[e.reg * 2] = v; c->xmm[e.reg * 2 + 1] = v; }
        else { vm_x_load(c, &e, &s, 16, 1); if (op == 0x12) { r.d[0] = s.d[0]; r.d[1] = s.d[0]; r.d[2] = s.d[2]; r.d[3] = s.d[2]; } else { r.d[0] = s.d[1]; r.d[1] = s.d[1]; r.d[2] = s.d[3]; r.d[3] = s.d[3]; } vm_x_put(c, e.reg, &r); }
        return 1;
    }
    return 0;
}

/* ---------------------------------------------------------------- Hilfen fuer 0F 38 */
static void vm_flags_ptest(vm_cpu* c, int zf, int cf) {
    c->eflags = (c->eflags & ~(VMF_OF | VMF_SF | VMF_AF | VMF_ZF | VMF_PF | VMF_CF)) | (zf ? VMF_ZF : 0) | (cf ? VMF_CF : 0);
}
static uint32_t vm_crc32c(uint32_t crc, uint64_t v, int bytes) {
    for (int i = 0; i < bytes; i++) { crc ^= (uint8_t)(v >> (8 * i)); for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0x82F63B78u & (uint32_t)-(int32_t)(crc & 1)); }
    return crc;
}
static uint64_t vm_bswap(uint64_t v, int sz) { return sz == 2 ? (uint64_t)__builtin_bswap16((uint16_t)v) : sz == 4 ? (uint64_t)__builtin_bswap32((uint32_t)v) : __builtin_bswap64(v); }

static int vm_op0f38(vm_cpu* c, int sz) {
    int mp = c->rep == 2 ? MP_F2 : c->rep == 1 ? MP_F3 : c->o66 ? MP_66 : MP_NONE;
    uint8_t op = FETCH8(c);
    vm_ea e; vm_x16 a, s, r;
    if (op == 0xF0 || op == 0xF1) {
        if (mp == MP_F2) {                                                   /* CRC32 */
            if (c->gen < 6) EXC_UD(c);
            vm_modrm(c, &e);
            int bytes = op == 0xF0 ? 1 : (c->rex & 8 ? 8 : (c->o66 ? 2 : 4));
            uint64_t v = vm_ea_get(c, &e, bytes);
            uint32_t crc = vm_crc32c((uint32_t)vm_getreg(c, e.reg, 4), v, bytes);
            vm_setreg(c, e.reg, crc, c->rex & 8 ? 8 : 4); return 1;
        }
        if (mp != MP_NONE && mp != MP_66) EXC_UD(c);                         /* MOVBE */
        vm_modrm(c, &e); if (!e.ismem) EXC_UD(c);
        if (sz == 1) EXC_UD(c);
        if (op == 0xF0) vm_setreg(c, e.reg, vm_bswap(vm_rd(c, e.sg, e.off, sz), sz), sz);
        else vm_wr(c, e.sg, e.off, vm_bswap(vm_getreg(c, e.reg, sz), sz), sz);
        return 1;
    }
    if (mp != MP_66) EXC_UD(c);
    vm_sse_chk(c);
    int sbytes = 16;
    switch (op) {                                                            /* Quellgroesse der Erweiterungen */
    case 0x20: case 0x30: sbytes = 8; break; case 0x21: case 0x31: sbytes = 4; break; case 0x22: case 0x32: sbytes = 2; break;
    case 0x23: case 0x33: sbytes = 8; break; case 0x24: case 0x34: sbytes = 4; break; case 0x25: case 0x35: sbytes = 8; break;
    default: break;
    }
    vm_modrm(c, &e); int d = e.reg;
    if (op == 0x2A) { if (!e.ismem) EXC_UD(c); vm_x_load(c, &e, &s, 16, 1); vm_x_put(c, d, &s); return 1; }
    vm_x_load(c, &e, &s, sbytes, (op >= 0x20 && op <= 0x35 && op != 0x28 && op != 0x29 && op != 0x2B) ? 0 : 1);
    vm_x_get(c, d, &a);
    __builtin_memset(&r, 0, 16);
    switch (op) {
    case 0x00: for (int i = 0; i < 16; i++) r.b[i] = (s.b[i] & 0x80) ? 0 : a.b[s.b[i] & 15]; break;
    case 0x01: for (int i = 0; i < 4; i++) { r.w[i] = (uint16_t)(a.w[2 * i] + a.w[2 * i + 1]); r.w[4 + i] = (uint16_t)(s.w[2 * i] + s.w[2 * i + 1]); } break;
    case 0x02: for (int i = 0; i < 2; i++) { r.d[i] = a.d[2 * i] + a.d[2 * i + 1]; r.d[2 + i] = s.d[2 * i] + s.d[2 * i + 1]; } break;
    case 0x03: for (int i = 0; i < 4; i++) { r.sw[i] = vm_sat16(a.sw[2 * i] + a.sw[2 * i + 1]); r.sw[4 + i] = vm_sat16(s.sw[2 * i] + s.sw[2 * i + 1]); } break;
    case 0x04: for (int i = 0; i < 8; i++) r.sw[i] = vm_sat16((int32_t)a.b[2 * i] * s.sb[2 * i] + (int32_t)a.b[2 * i + 1] * s.sb[2 * i + 1]); break;
    case 0x05: for (int i = 0; i < 4; i++) { r.w[i] = (uint16_t)(a.w[2 * i] - a.w[2 * i + 1]); r.w[4 + i] = (uint16_t)(s.w[2 * i] - s.w[2 * i + 1]); } break;
    case 0x06: for (int i = 0; i < 2; i++) { r.d[i] = a.d[2 * i] - a.d[2 * i + 1]; r.d[2 + i] = s.d[2 * i] - s.d[2 * i + 1]; } break;
    case 0x07: for (int i = 0; i < 4; i++) { r.sw[i] = vm_sat16(a.sw[2 * i] - a.sw[2 * i + 1]); r.sw[4 + i] = vm_sat16(s.sw[2 * i] - s.sw[2 * i + 1]); } break;
    case 0x08: for (int i = 0; i < 16; i++) r.sb[i] = s.sb[i] < 0 ? (int8_t)-a.sb[i] : s.sb[i] == 0 ? 0 : a.sb[i]; break;
    case 0x09: for (int i = 0; i < 8; i++) r.sw[i] = s.sw[i] < 0 ? (int16_t)-a.sw[i] : s.sw[i] == 0 ? 0 : a.sw[i]; break;
    case 0x0A: for (int i = 0; i < 4; i++) r.sd[i] = s.sd[i] < 0 ? (int32_t)(0u - a.d[i]) : s.sd[i] == 0 ? 0 : a.sd[i]; break;
    case 0x0B: for (int i = 0; i < 8; i++) r.sw[i] = (int16_t)(((((int32_t)a.sw[i] * s.sw[i]) >> 14) + 1) >> 1); break;
    case 0x10: { vm_x16 m; vm_x_get(c, 0, &m); for (int i = 0; i < 16; i++) r.b[i] = (m.b[i] & 0x80) ? s.b[i] : a.b[i]; break; }
    case 0x14: { vm_x16 m; vm_x_get(c, 0, &m); for (int i = 0; i < 4; i++) r.d[i] = (m.d[i] & 0x80000000u) ? s.d[i] : a.d[i]; break; }
    case 0x15: { vm_x16 m; vm_x_get(c, 0, &m); for (int i = 0; i < 2; i++) r.q[i] = (m.q[i] >> 63) ? s.q[i] : a.q[i]; break; }
    case 0x17: vm_flags_ptest(c, !((a.q[0] & s.q[0]) | (a.q[1] & s.q[1])), !((~a.q[0] & s.q[0]) | (~a.q[1] & s.q[1]))); return 1;
    case 0x1C: for (int i = 0; i < 16; i++) r.b[i] = (uint8_t)(s.sb[i] < 0 ? -s.sb[i] : s.sb[i]); break;
    case 0x1D: for (int i = 0; i < 8; i++) r.w[i] = (uint16_t)(s.sw[i] < 0 ? -s.sw[i] : s.sw[i]); break;
    case 0x1E: for (int i = 0; i < 4; i++) r.d[i] = (uint32_t)(s.sd[i] < 0 ? 0u - s.d[i] : s.d[i]); break;
    case 0x20: for (int i = 0; i < 8; i++) r.sw[i] = s.sb[i]; break;
    case 0x21: for (int i = 0; i < 4; i++) r.sd[i] = s.sb[i]; break;
    case 0x22: for (int i = 0; i < 2; i++) r.sq[i] = s.sb[i]; break;
    case 0x23: for (int i = 0; i < 4; i++) r.sd[i] = s.sw[i]; break;
    case 0x24: for (int i = 0; i < 2; i++) r.sq[i] = s.sw[i]; break;
    case 0x25: for (int i = 0; i < 2; i++) r.sq[i] = s.sd[i]; break;
    case 0x28: r.sq[0] = (int64_t)a.sd[0] * s.sd[0]; r.sq[1] = (int64_t)a.sd[2] * s.sd[2]; break;
    case 0x29: for (int i = 0; i < 2; i++) r.q[i] = a.q[i] == s.q[i] ? ~0ull : 0; break;
    case 0x2B: for (int i = 0; i < 4; i++) { int32_t v = a.sd[i]; r.w[i] = v < 0 ? 0 : v > 65535 ? 65535 : (uint16_t)v; v = s.sd[i]; r.w[4 + i] = v < 0 ? 0 : v > 65535 ? 65535 : (uint16_t)v; } break;
    case 0x30: for (int i = 0; i < 8; i++) r.w[i] = s.b[i]; break;
    case 0x31: for (int i = 0; i < 4; i++) r.d[i] = s.b[i]; break;
    case 0x32: for (int i = 0; i < 2; i++) r.q[i] = s.b[i]; break;
    case 0x33: for (int i = 0; i < 4; i++) r.d[i] = s.w[i]; break;
    case 0x34: for (int i = 0; i < 2; i++) r.q[i] = s.w[i]; break;
    case 0x35: for (int i = 0; i < 2; i++) r.q[i] = s.d[i]; break;
    case 0x37: for (int i = 0; i < 2; i++) r.q[i] = a.sq[i] > s.sq[i] ? ~0ull : 0; break;
    case 0x38: for (int i = 0; i < 16; i++) r.sb[i] = a.sb[i] < s.sb[i] ? a.sb[i] : s.sb[i]; break;
    case 0x39: for (int i = 0; i < 4; i++) r.sd[i] = a.sd[i] < s.sd[i] ? a.sd[i] : s.sd[i]; break;
    case 0x3A: for (int i = 0; i < 8; i++) r.w[i] = a.w[i] < s.w[i] ? a.w[i] : s.w[i]; break;
    case 0x3B: for (int i = 0; i < 4; i++) r.d[i] = a.d[i] < s.d[i] ? a.d[i] : s.d[i]; break;
    case 0x3C: for (int i = 0; i < 16; i++) r.sb[i] = a.sb[i] > s.sb[i] ? a.sb[i] : s.sb[i]; break;
    case 0x3D: for (int i = 0; i < 4; i++) r.sd[i] = a.sd[i] > s.sd[i] ? a.sd[i] : s.sd[i]; break;
    case 0x3E: for (int i = 0; i < 8; i++) r.w[i] = a.w[i] > s.w[i] ? a.w[i] : s.w[i]; break;
    case 0x3F: for (int i = 0; i < 4; i++) r.d[i] = a.d[i] > s.d[i] ? a.d[i] : s.d[i]; break;
    case 0x40: for (int i = 0; i < 4; i++) r.d[i] = a.d[i] * s.d[i]; break;
    case 0x41: { int m = 0; for (int i = 1; i < 8; i++) if (s.w[i] < s.w[m]) m = i; r.w[0] = s.w[m]; r.w[1] = (uint16_t)m; break; }
    default: EXC_UD(c);
    }
    vm_x_put(c, d, &r); return 1;
}

/* ---------------------------------------------------------------- Hilfen fuer 0F 3A */
static float vm_rnd_f2(float x, int mode);
static float vm_rnd_f(float x, int mode) {
    unsigned sv_ = _mm_getcsr(); _mm_setcsr(0x1F80);
    if (vm_rnd_daz) { union { float f; uint32_t u; } q_; q_.f = x; if (!((q_.u >> 23) & 255) && (q_.u & 0x7FFFFF)) { q_.u &= 0x80000000u; x = q_.f; } }
    float rr_ = vm_rnd_f2(x, mode); _mm_setcsr(sv_); return rr_;
}
static float vm_rnd_f2(float x, int mode) {
    union { float f; uint32_t u; } k; k.f = x;
    if (((k.u >> 23) & 255) == 255) { if ((k.u & 0x7FFFFF) && !(k.u & 0x400000)) vm_rnd_ie = 1; if (k.u & 0x7FFFFF) k.u |= 0x400000; return k.f; }
    if (((k.u >> 23) & 255) >= 150) return x;
    float t = (float)(int32_t)x, r;
    switch (mode) {
    case 0: { float ax = x < 0 ? -x : x; float m = 8388608.0f; volatile float y = ax + m; y = y - m; r = x < 0 ? -y : y; break; }
    case 1: r = t > x ? t - 1 : t; break;
    case 2: r = t < x ? t + 1 : t; break;
    default: r = t; break;
    }
    if (r == 0) { union { float f; uint32_t u; } z; z.f = 0; z.u |= k.u & 0x80000000u; return z.f; }
    return r;
}
static double vm_rnd_d2(double x, int mode);
static double vm_rnd_d(double x, int mode) {
    unsigned sv_ = _mm_getcsr(); _mm_setcsr(0x1F80);
    if (vm_rnd_daz) { union { double f; uint64_t u; } q_; q_.f = x; if (!((q_.u >> 52) & 2047) && (q_.u & 0xFFFFFFFFFFFFFull)) { q_.u &= 0x8000000000000000ull; x = q_.f; } }
    double rr_ = vm_rnd_d2(x, mode); _mm_setcsr(sv_); return rr_;
}
static double vm_rnd_d2(double x, int mode) {
    union { double f; uint64_t u; } k; k.f = x;
    if (((k.u >> 52) & 2047) == 2047) { if ((k.u & 0xFFFFFFFFFFFFFull) && !(k.u & 0x8000000000000ull)) vm_rnd_ie = 1; if (k.u & 0xFFFFFFFFFFFFFull) k.u |= 0x8000000000000ull; return k.f; }
    if (((k.u >> 52) & 2047) >= 1075) return x;
    double t = (double)(int64_t)x, r;
    switch (mode) {
    case 0: { double ax = x < 0 ? -x : x; double m = 4503599627370496.0; volatile double y = ax + m; y = y - m; r = x < 0 ? -y : y; break; }
    case 1: r = t > x ? t - 1 : t; break;
    case 2: r = t < x ? t + 1 : t; break;
    default: r = t; break;
    }
    if (r == 0) { union { double f; uint64_t u; } z; z.f = 0; z.u |= k.u & 0x8000000000000000ull; return z.f; }
    return r;
}
static void vm_clmul(uint64_t a, uint64_t b, uint64_t* lo, uint64_t* hi) {
    uint64_t l = 0, h = 0;
    for (int i = 0; i < 64; i++) if ((b >> i) & 1) { l ^= a << i; if (i) h ^= a >> (64 - i); }
    *lo = l; *hi = h;
}
/* Zeichenkettenvergleich (PCMPxSTRx) */
static void vm_pcmpstr(vm_cpu* c, vm_x16* A, vm_x16* B, unsigned im, int expl, int idx) {
    int wide = im & 1, sgn = (im >> 1) & 1, agg = (im >> 2) & 3, pol = (im >> 4) & 3, n = wide ? 8 : 16;
    int la, lb;
    if (expl) {
        int64_t ra = (int32_t)c->r[VM_EAX], rb = (int32_t)c->r[VM_EDX];
        if (c->rex & 8) { ra = (int64_t)c->r[VM_EAX]; rb = (int64_t)c->r[VM_EDX]; }
        if (ra < 0) ra = -ra; if (rb < 0) rb = -rb;
        la = ra > n ? n : (int)ra; lb = rb > n ? n : (int)rb;
    } else {
        la = lb = n;
        for (int i = 0; i < n; i++) if ((wide ? A->w[i] : A->b[i]) == 0) { la = i; break; }
        for (int i = 0; i < n; i++) if ((wide ? B->w[i] : B->b[i]) == 0) { lb = i; break; }
    }
#define EL(X, i) (wide ? (sgn ? (int32_t)(X)->sw[i] : (int32_t)(X)->w[i]) : (sgn ? (int32_t)(X)->sb[i] : (int32_t)(X)->b[i]))
    uint32_t res = 0;
    if (agg == 0) {
        for (int j = 0; j < n; j++) { int hit = 0; if (j < lb) for (int i = 0; i < la; i++) if (EL(A, i) == EL(B, j)) hit = 1; if (hit) res |= 1u << j; }
    } else if (agg == 1) {
        for (int j = 0; j < n; j++) { int hit = 0; if (j < lb) for (int i = 0; i + 1 < la + (la & 1 ? 0 : 0) && i + 1 < n; i += 2) { if (i + 1 >= la) break; if (EL(A, i) <= EL(B, j) && EL(B, j) <= EL(A, i + 1)) hit = 1; } if (hit) res |= 1u << j; }
    } else if (agg == 2) {
        for (int i = 0; i < n; i++) { int va = i < la, vb = i < lb, r; if (va && vb) r = EL(A, i) == EL(B, i); else if (!va && !vb) r = 1; else r = 0; if (r) res |= 1u << i; }
    } else {
        for (int j = 0; j < n; j++) { int r = 1; for (int k = 0; j + k < n; k++) { if (k >= la) break; if (j + k >= lb) { r = 0; break; } if (EL(A, k) != EL(B, j + k)) { r = 0; break; } } if (r) res |= 1u << j; }
    }
#undef EL
    uint32_t full = (1u << n) - 1;
    if (pol == 1) res = ~res & full; else if (pol == 3) { for (int j = 0; j < lb; j++) res ^= 1u << j; res &= full; }
    uint32_t f = c->eflags & ~(VMF_OF | VMF_SF | VMF_AF | VMF_ZF | VMF_PF | VMF_CF);
    if (res) f |= VMF_CF;
    if (lb < n) f |= VMF_ZF;
    if (la < n) f |= VMF_SF;
    if (res & 1) f |= VMF_OF;
    c->eflags = f;
    if (idx) {
        uint32_t i = res == 0 ? (uint32_t)n : ((im & 0x40) ? (uint32_t)(31 - __builtin_clz(res)) : (uint32_t)__builtin_ctz(res));
        c->r[VM_ECX] = i;
    } else {
        vm_x16 o; __builtin_memset(&o, 0, 16);
        if (im & 0x40) { for (int i = 0; i < n; i++) if ((res >> i) & 1) { if (wide) o.w[i] = 0xFFFF; else o.b[i] = 0xFF; } }
        else o.d[0] = res;
        vm_x_put(c, 0, &o);
    }
}

static int vm_op0f3a(vm_cpu* c, int sz) {
    int mp = c->rep == 2 ? MP_F2 : c->rep == 1 ? MP_F3 : c->o66 ? MP_66 : MP_NONE;
    uint8_t op = FETCH8(c);
    vm_ea e; vm_x16 a, s, r;
    if (mp != MP_66) EXC_UD(c);
    vm_sse_chk(c);
    vm_modrm_i(c, &e, 1); int d = e.reg;
    int bytes = 16;
    switch (op) {
    case 0x0A: bytes = 4; break; case 0x0B: bytes = 8; break;
    case 0x14: case 0x15: case 0x16: case 0x17: case 0x20: case 0x22: bytes = 0; break;
    case 0x21: bytes = 4; break;
    default: break;
    }
    vm_x_get(c, d, &a);
    /* Befehle mit allgemeinem Register / Speicher als Ziel oder Quelle */
    if (op >= 0x14 && op <= 0x17) {
        unsigned im = FETCH8(c);
        vm_x_get(c, d, &a);
        uint64_t v;
        int w = 0;
        switch (op) {
        case 0x14: v = a.b[im & 15]; w = 1; break;
        case 0x15: v = a.w[im & 7]; w = 2; break;
        case 0x16: if (c->rex & 8) { v = a.q[im & 1]; w = 8; } else { v = a.d[im & 3]; w = 4; } break;
        default: v = a.d[im & 3]; w = 4; break;
        }
        if (e.ismem) vm_wr(c, e.sg, e.off, v, w);
        else vm_setreg(c, e.rm, v, (op == 0x16 && (c->rex & 8)) ? 8 : 4);
        return 1;
    }
    if (op == 0x20 || op == 0x22) {
        int w = op == 0x20 ? 1 : ((c->rex & 8) ? 8 : 4);
        uint64_t v = e.ismem ? vm_rd(c, e.sg, e.off, w) : (vm_getreg(c, e.rm, 4) | (w == 8 ? vm_getreg(c, e.rm, 8) & 0 : 0));
        if (!e.ismem && w == 8) v = c->r[e.rm];
        unsigned im = FETCH8(c);
        if (w == 1) a.b[im & 15] = (uint8_t)v; else if (w == 4) a.d[im & 3] = (uint32_t)v; else a.q[im & 1] = v;
        vm_x_put(c, d, &a); return 1;
    }
    if (op == 0x21) {                                                        /* INSERTPS */
        uint32_t sv;
        if (e.ismem) sv = (uint32_t)vm_rd(c, e.sg, e.off, 4); else { vm_x16 t; vm_x_get(c, e.rm, &t); sv = 0; unsigned im0 = 0; (void)im0; __builtin_memcpy(&r, &t, 16); sv = 0; }
        unsigned im = FETCH8(c);
        if (!e.ismem) { vm_x16 t; vm_x_get(c, e.rm, &t); sv = t.d[(im >> 6) & 3]; }
        a.d[(im >> 4) & 3] = sv;
        for (int i = 0; i < 4; i++) if ((im >> i) & 1) a.d[i] = 0;
        vm_x_put(c, d, &a); return 1;
    }
    vm_x_load(c, &e, &s, bytes, (op == 0x0A || op == 0x0B || op >= 0x60) ? 0 : 1);
    unsigned im = FETCH8(c);
    __builtin_memset(&r, 0, 16);
    vm_rnd_ie = 0; vm_rnd_daz = (c->mxcsr >> 6) & 1;
    switch (op) {
    case 0x08: { unsigned o = vm_csr_on(c); int m = (im & 4) ? (int)((c->mxcsr >> 13) & 3) : (int)(im & 3); vm_csr_off(c, o); for (int i = 0; i < 4; i++) r.f[i] = vm_rnd_f(s.f[i], m); break; }
    case 0x09: { int m = (im & 4) ? (int)((c->mxcsr >> 13) & 3) : (int)(im & 3); for (int i = 0; i < 2; i++) r.df[i] = vm_rnd_d(s.df[i], m); break; }
    case 0x0A: { int m = (im & 4) ? (int)((c->mxcsr >> 13) & 3) : (int)(im & 3); r = a; r.f[0] = vm_rnd_f(s.f[0], m); break; }
    case 0x0B: { int m = (im & 4) ? (int)((c->mxcsr >> 13) & 3) : (int)(im & 3); r = a; r.df[0] = vm_rnd_d(s.df[0], m); break; }
    case 0x0C: for (int i = 0; i < 4; i++) r.d[i] = (im >> i) & 1 ? s.d[i] : a.d[i]; break;
    case 0x0D: for (int i = 0; i < 2; i++) r.q[i] = (im >> i) & 1 ? s.q[i] : a.q[i]; break;
    case 0x0E: for (int i = 0; i < 8; i++) r.w[i] = (im >> i) & 1 ? s.w[i] : a.w[i]; break;
    case 0x0F: { uint8_t t[32]; __builtin_memcpy(t, s.b, 16); __builtin_memcpy(t + 16, a.b, 16); for (int i = 0; i < 16; i++) r.b[i] = (im + (unsigned)i) < 32 ? t[im + (unsigned)i] : 0; break; }
    case 0x40: { unsigned o_ = vm_csr_on(c); float p[4]; for (int i = 0; i < 4; i++) p[i] = ((im >> (4 + i)) & 1) ? vm_fmul(s.f[i], a.f[i]) : 0.0f;
        float sum = vm_fadd(vm_fadd(p[0], p[1]), vm_fadd(p[2], p[3])); for (int i = 0; i < 4; i++) r.f[i] = (im >> i) & 1 ? sum : 0.0f; vm_csr_off(c, o_); break; }
    case 0x41: { unsigned o_ = vm_csr_on(c); double p0 = (im & 0x10) ? vm_dmul(s.df[0], a.df[0]) : 0.0, p1 = (im & 0x20) ? vm_dmul(s.df[1], a.df[1]) : 0.0;
        double sum = vm_dadd(p0, p1); for (int i = 0; i < 2; i++) r.df[i] = (im >> i) & 1 ? sum : 0.0; vm_csr_off(c, o_); break; }
    case 0x42: { int so = (int)((im >> 2) & 1) * 4, ao = (int)(im & 3) * 4;
        for (int i = 0; i < 8; i++) { int sum = 0; for (int k = 0; k < 4; k++) { int x = (int)a.b[so + i + k], y = (int)s.b[ao + k]; sum += x > y ? x - y : y - x; } r.w[i] = (uint16_t)sum; } break; }
    case 0x44: { uint64_t lo, hi; vm_clmul(a.q[im & 1], s.q[(im >> 4) & 1], &lo, &hi); r.q[0] = lo; r.q[1] = hi; break; }
    case 0x60: case 0x61: case 0x62: case 0x63:
        vm_pcmpstr(c, &a, &s, im, op < 0x62, op & 1); return 1;
    default: EXC_UD(c);
    }
    if (vm_rnd_ie) c->mxcsr |= 1;
    vm_x_put(c, d, &r); return 1;
}
