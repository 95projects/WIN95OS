#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""Erzeugt ein WebAssembly-Testmodul (je Operation eine Funktion) und die Fallliste fuer den Vergleich Node <-> eigene Engine."""
import struct, sys, itertools

def u(n):
    out = bytearray()
    while True:
        b = n & 0x7f; n >>= 7
        if n: out.append(b | 0x80)
        else: out.append(b); return bytes(out)
def sg(n):
    out = bytearray()
    while True:
        b = n & 0x7f; n >>= 7
        if (n == 0 and not b & 0x40) or (n == -1 and b & 0x40): out.append(b); return bytes(out)
        out.append(b | 0x80)
I32, I64, F32, F64, V128 = 0x7f, 0x7e, 0x7d, 0x7c, 0x7b
TN = {I32: 'i32', I64: 'i64', F32: 'f32', F64: 'f64'}
def vec(items): return u(len(items)) + b''.join(items)
def section(i, body): return bytes([i]) + u(len(body)) + body
def name(s): b = s.encode(); return u(len(b)) + b

class Mod:
    def __init__(self): self.types = []; self.funcs = []; self.exports = []
    def add(self, nm, params, results, body, locals_=()):
        t = (tuple(params), tuple(results))
        if t not in self.types: self.types.append(t)
        ti = self.types.index(t)
        loc = b''.join(u(1) + bytes([x]) for x in locals_)
        code = u(len(locals_)) + loc + body + b'\x0b'
        self.funcs.append((ti, code)); self.exports.append((nm, len(self.funcs) - 1, params, results))
    def bytes(self):
        ts = vec([b'\x60' + vec([bytes([p]) for p in pa]) + vec([bytes([r]) for r in re]) for pa, re in self.types])
        fs = vec([u(ti) for ti, _ in self.funcs])
        es = vec([name(n) + b'\x00' + u(i) for n, i, _, _ in self.exports])
        cs = vec([u(len(c)) + c for _, c in self.funcs])
        return b'\0asm\1\0\0\0' + section(1, ts) + section(3, fs) + section(7, es) + section(10, cs)

def lg(i): return b'\x20' + u(i)

NUM = []   # (name, op bytes, params, result)
def rng(lo, hi, names, a, b, o):
    for k, op in enumerate(range(lo, hi + 1)):
        NUM.append((names[k], bytes([op]), [a] + ([b] if b else []), o))
i32cmp = 'eq ne lt_s lt_u gt_s gt_u le_s le_u ge_s ge_u'.split()
NUM.append(('i32.eqz', b'\x45', [I32], I32))
rng(0x46, 0x4F, ['i32.' + x for x in i32cmp], I32, I32, I32)
NUM.append(('i64.eqz', b'\x50', [I64], I32))
rng(0x51, 0x5A, ['i64.' + x for x in i32cmp], I64, I64, I32)
fcmp = 'eq ne lt gt le ge'.split()
rng(0x5B, 0x60, ['f32.' + x for x in fcmp], F32, F32, I32)
rng(0x61, 0x66, ['f64.' + x for x in fcmp], F64, F64, I32)
rng(0x67, 0x69, ['i32.clz', 'i32.ctz', 'i32.popcnt'], I32, None, I32)
ib = 'add sub mul div_s div_u rem_s rem_u and or xor shl shr_s shr_u rotl rotr'.split()
rng(0x6A, 0x78, ['i32.' + x for x in ib], I32, I32, I32)
rng(0x79, 0x7B, ['i64.clz', 'i64.ctz', 'i64.popcnt'], I64, None, I64)
rng(0x7C, 0x8A, ['i64.' + x for x in ib], I64, I64, I64)
fu = 'abs neg ceil floor trunc nearest sqrt'.split(); fb = 'add sub mul div min max copysign'.split()
rng(0x8B, 0x91, ['f32.' + x for x in fu], F32, None, F32)
rng(0x92, 0x98, ['f32.' + x for x in fb], F32, F32, F32)
rng(0x99, 0x9F, ['f64.' + x for x in fu], F64, None, F64)
rng(0xA0, 0xA6, ['f64.' + x for x in fb], F64, F64, F64)
conv = [(0xA7, 'i32.wrap_i64', I64, I32), (0xA8, 'i32.trunc_f32_s', F32, I32), (0xA9, 'i32.trunc_f32_u', F32, I32), (0xAA, 'i32.trunc_f64_s', F64, I32),
        (0xAB, 'i32.trunc_f64_u', F64, I32), (0xAC, 'i64.extend_i32_s', I32, I64), (0xAD, 'i64.extend_i32_u', I32, I64), (0xAE, 'i64.trunc_f32_s', F32, I64),
        (0xAF, 'i64.trunc_f32_u', F32, I64), (0xB0, 'i64.trunc_f64_s', F64, I64), (0xB1, 'i64.trunc_f64_u', F64, I64), (0xB2, 'f32.convert_i32_s', I32, F32),
        (0xB3, 'f32.convert_i32_u', I32, F32), (0xB4, 'f32.convert_i64_s', I64, F32), (0xB5, 'f32.convert_i64_u', I64, F32), (0xB6, 'f32.demote_f64', F64, F32),
        (0xB7, 'f64.convert_i32_s', I32, F64), (0xB8, 'f64.convert_i32_u', I32, F64), (0xB9, 'f64.convert_i64_s', I64, F64), (0xBA, 'f64.convert_i64_u', I64, F64),
        (0xBB, 'f64.promote_f32', F32, F64), (0xBC, 'i32.reinterpret_f32', F32, I32), (0xBD, 'i64.reinterpret_f64', F64, I64), (0xBE, 'f32.reinterpret_i32', I32, F32),
        (0xBF, 'f64.reinterpret_i64', I64, F64), (0xC0, 'i32.extend8_s', I32, I32), (0xC1, 'i32.extend16_s', I32, I32), (0xC2, 'i64.extend8_s', I64, I64),
        (0xC3, 'i64.extend16_s', I64, I64), (0xC4, 'i64.extend32_s', I64, I64)]
for op, n, a, o in conv: NUM.append((n, bytes([op]), [a], o))
sat = [('i32.trunc_sat_f32_s', F32, I32), ('i32.trunc_sat_f32_u', F32, I32), ('i32.trunc_sat_f64_s', F64, I32), ('i32.trunc_sat_f64_u', F64, I32),
       ('i64.trunc_sat_f32_s', F32, I64), ('i64.trunc_sat_f32_u', F32, I64), ('i64.trunc_sat_f64_s', F64, I64), ('i64.trunc_sat_f64_u', F64, I64)]
for k, (n, a, o) in enumerate(sat): NUM.append((n, b'\xfc' + u(k), [a], o))

# Werte
I32V = [0, 1, 2, 3, 0xffffffff, 0x7fffffff, 0x80000000, 0x12345678, 31, 32, 33, 0xff, 0x100, 0xffff, 0x10000, 0xdeadbeef, 0x80, 0x8000]
I64V = [0, 1, 2, 0xffffffffffffffff, 0x7fffffffffffffff, 0x8000000000000000, 0x123456789abcdef0, 63, 64, 65, 0xffffffff, 0x100000000, 0x80000000, 0xff, 0x8000, 0xdeadbeefcafebabe]
def f32b(x): return struct.unpack('<I', struct.pack('<f', x))[0]
def f64b(x): return struct.unpack('<Q', struct.pack('<d', x))[0]
FV = [0.0, -0.0, 1.0, -1.0, 0.5, -0.5, 1.5, -1.5, 2.5, -2.5, 3.5, 0.49999997, 2147483520.0, 2147483648.0, -2147483648.0, -2147483904.0, 4294967296.0, 4294967040.0,
      9223372036854775808.0, -9223372036854775808.0, 1.8446744073709552e19, 1e-45, 1.17549435e-38, 3.4028234663852886e38, 4503599627370496.0, 4503599627370495.5, 123456.789, -0.25, 1e10, 100.0, 0.1, 255.5]
INF = float('inf')
F32V = sorted(set([f32b(x) for x in FV if abs(x) < 3.5e38 or x == 0] + [0x7f800000, 0xff800000, 0x7fc00000, 0xffc00000, 0x7f7fffff, 0x00000001, 0x80000001]))
F64V = sorted(set([f64b(x) for x in FV] + [f64b(INF), f64b(-INF), 0x7ff8000000000000, 0xfff8000000000000, 0x7fefffffffffffff, 1, 0x8000000000000001, f64b(2147483647.9), f64b(-2147483648.9), f64b(4294967295.9), f64b(-0.9999999), f64b(-1.0000001)]))
VALS = {I32: I32V, I64: I64V, F32: F32V, F64: F64V}
def argstr(t, v): return '%s:%x' % (TN[t], v)

def build_numeric():
    m = Mod(); cases = []
    for n, opb, params, res in NUM:
        body = b''.join(lg(i) for i in range(len(params))) + opb
        fn = n.replace('.', '_')
        m.add(fn, params, [res], body)
        lists = [VALS[t] for t in params]
        if len(params) == 2:
            for a in lists[0]:
                for b in lists[1]: cases.append('%s %s %s' % (fn, argstr(params[0], a), argstr(params[1], b)))
        else:
            for a in lists[0]: cases.append('%s %s' % (fn, argstr(params[0], a)))
    return m, cases

# ── SIMD ──
SIMD_UN = {}   # sub -> (name)
simd_names = {}
def sn(lo, names):
    for k, n in enumerate(names.split()):
        simd_names[lo + k] = n
sn(0x23, 'i8x16.eq i8x16.ne i8x16.lt_s i8x16.lt_u i8x16.gt_s i8x16.gt_u i8x16.le_s i8x16.le_u i8x16.ge_s i8x16.ge_u')
sn(0x2d, 'i16x8.eq i16x8.ne i16x8.lt_s i16x8.lt_u i16x8.gt_s i16x8.gt_u i16x8.le_s i16x8.le_u i16x8.ge_s i16x8.ge_u')
sn(0x37, 'i32x4.eq i32x4.ne i32x4.lt_s i32x4.lt_u i32x4.gt_s i32x4.gt_u i32x4.le_s i32x4.le_u i32x4.ge_s i32x4.ge_u')
sn(0x41, 'f32x4.eq f32x4.ne f32x4.lt f32x4.gt f32x4.le f32x4.ge f64x2.eq f64x2.ne f64x2.lt f64x2.gt f64x2.le f64x2.ge')
sn(0x4d, 'v128.not v128.and v128.andnot v128.or v128.xor v128.bitselect v128.any_true')
sn(0x5e, 'f32x4.demote_f64x2_zero f64x2.promote_low_f32x4 i8x16.abs i8x16.neg i8x16.popcnt i8x16.all_true i8x16.bitmask i8x16.narrow_i16x8_s i8x16.narrow_i16x8_u f32x4.ceil f32x4.floor f32x4.trunc f32x4.nearest i8x16.shl i8x16.shr_s i8x16.shr_u i8x16.add i8x16.add_sat_s i8x16.add_sat_u i8x16.sub i8x16.sub_sat_s i8x16.sub_sat_u f64x2.ceil f64x2.floor i8x16.min_s i8x16.min_u i8x16.max_s i8x16.max_u f64x2.trunc i8x16.avgr_u i16x8.extadd_pairwise_i8x16_s i16x8.extadd_pairwise_i8x16_u i32x4.extadd_pairwise_i16x8_s i32x4.extadd_pairwise_i16x8_u')
sn(0x80, 'i16x8.abs i16x8.neg i16x8.q15mulr_sat_s i16x8.all_true i16x8.bitmask i16x8.narrow_i32x4_s i16x8.narrow_i32x4_u i16x8.extend_low_i8x16_s i16x8.extend_high_i8x16_s i16x8.extend_low_i8x16_u i16x8.extend_high_i8x16_u i16x8.shl i16x8.shr_s i16x8.shr_u i16x8.add i16x8.add_sat_s i16x8.add_sat_u i16x8.sub i16x8.sub_sat_s i16x8.sub_sat_u f64x2.nearest i16x8.mul i16x8.min_s i16x8.min_u i16x8.max_s i16x8.max_u')
sn(0x9b, 'i16x8.avgr_u i16x8.extmul_low_i8x16_s i16x8.extmul_high_i8x16_s i16x8.extmul_low_i8x16_u i16x8.extmul_high_i8x16_u i32x4.abs i32x4.neg')
sn(0xa3, 'i32x4.all_true i32x4.bitmask')
sn(0xa7, 'i32x4.extend_low_i16x8_s i32x4.extend_high_i16x8_s i32x4.extend_low_i16x8_u i32x4.extend_high_i16x8_u i32x4.shl i32x4.shr_s i32x4.shr_u i32x4.add')
simd_names[0xb1] = 'i32x4.sub'
sn(0xb5, 'i32x4.mul i32x4.min_s i32x4.min_u i32x4.max_s i32x4.max_u i32x4.dot_i16x8_s')
sn(0xbc, 'i32x4.extmul_low_i16x8_s i32x4.extmul_high_i16x8_s i32x4.extmul_low_i16x8_u i32x4.extmul_high_i16x8_u i64x2.abs i64x2.neg')
sn(0xc3, 'i64x2.all_true i64x2.bitmask')
sn(0xc7, 'i64x2.extend_low_i32x4_s i64x2.extend_high_i32x4_s i64x2.extend_low_i32x4_u i64x2.extend_high_i32x4_u i64x2.shl i64x2.shr_s i64x2.shr_u i64x2.add')
simd_names[0xd1] = 'i64x2.sub'
sn(0xd5, 'i64x2.mul i64x2.eq i64x2.ne i64x2.lt_s i64x2.gt_s i64x2.le_s i64x2.ge_s i64x2.extmul_low_i32x4_s i64x2.extmul_high_i32x4_s i64x2.extmul_low_i32x4_u i64x2.extmul_high_i32x4_u f32x4.abs f32x4.neg')
simd_names[0xe3] = 'f32x4.sqrt'
sn(0xe4, 'f32x4.add f32x4.sub f32x4.mul f32x4.div f32x4.min f32x4.max f32x4.pmin f32x4.pmax f64x2.abs f64x2.neg')
simd_names[0xef] = 'f64x2.sqrt'
sn(0xf0, 'f64x2.add f64x2.sub f64x2.mul f64x2.div f64x2.min f64x2.max f64x2.pmin f64x2.pmax i32x4.trunc_sat_f32x4_s i32x4.trunc_sat_f32x4_u f32x4.convert_i32x4_s f32x4.convert_i32x4_u i32x4.trunc_sat_f64x2_s_zero i32x4.trunc_sat_f64x2_u_zero f64x2.convert_low_i32x4_s f64x2.convert_low_i32x4_u')
simd_names[0x0e] = 'i8x16.swizzle'
SHIFT = {n for n in simd_names.values() if '.shl' in n or '.shr_' in n}
UNARY = set('v128.not f32x4.demote_f64x2_zero f64x2.promote_low_f32x4 i8x16.abs i8x16.neg i8x16.popcnt f32x4.ceil f32x4.floor f32x4.trunc f32x4.nearest f64x2.ceil f64x2.floor f64x2.trunc f64x2.nearest i16x8.extadd_pairwise_i8x16_s i16x8.extadd_pairwise_i8x16_u i32x4.extadd_pairwise_i16x8_s i32x4.extadd_pairwise_i16x8_u i16x8.abs i16x8.neg i16x8.extend_low_i8x16_s i16x8.extend_high_i8x16_s i16x8.extend_low_i8x16_u i16x8.extend_high_i8x16_u i32x4.abs i32x4.neg i32x4.extend_low_i16x8_s i32x4.extend_high_i16x8_s i32x4.extend_low_i16x8_u i32x4.extend_high_i16x8_u i64x2.abs i64x2.neg i64x2.extend_low_i32x4_s i64x2.extend_high_i32x4_s i64x2.extend_low_i32x4_u i64x2.extend_high_i32x4_u f32x4.abs f32x4.neg f32x4.sqrt f64x2.abs f64x2.neg f64x2.sqrt i32x4.trunc_sat_f32x4_s i32x4.trunc_sat_f32x4_u f32x4.convert_i32x4_s f32x4.convert_i32x4_u i32x4.trunc_sat_f64x2_s_zero i32x4.trunc_sat_f64x2_u_zero f64x2.convert_low_i32x4_s f64x2.convert_low_i32x4_u'.split())
TO_I32 = set('v128.any_true i8x16.all_true i8x16.bitmask i16x8.all_true i16x8.bitmask i32x4.all_true i32x4.bitmask i64x2.all_true i64x2.bitmask'.split())
TERN = {'v128.bitselect'}
FLOATRES = lambda n: n.startswith('f32x4.') and not n.split('.')[1].startswith(('eq', 'ne', 'lt', 'gt', 'le', 'ge')) or n.startswith('f64x2.') and not n.split('.')[1].startswith(('eq', 'ne', 'lt', 'gt', 'le', 'ge'))
FLOATRES32 = lambda n: n.startswith('f32x4.') and n.split('.')[1] not in ('eq','ne','lt','gt','le','ge')
FLOATRES64 = lambda n: n.startswith('f64x2.') and n.split('.')[1] not in ('eq','ne','lt','gt','le','ge')
def fl32(*xs): return b''.join(struct.pack('<I', f32b(x) if isinstance(x, float) else x) for x in xs)
def fl64(*xs): return b''.join(struct.pack('<Q', f64b(x) if isinstance(x, float) else x) for x in xs)
V128V = [
    bytes(16), b'\xff' * 16, b'\x80' * 16, b'\x7f' * 16, bytes(range(16)), bytes(range(0xf0, 0x100)) + bytes(range(0, 0)) if False else bytes(range(0xf0, 0x100)),
    struct.pack('<8h', -32768, 32767, -1, 1, 0, 255, -255, 12345), struct.pack('<4i', -2147483648, 2147483647, -1, 65536),
    struct.pack('<4I', 0xffffffff, 0x80000000, 1, 0x7fffffff), struct.pack('<2q', -9223372036854775808, 9223372036854775807), struct.pack('<2Q', 0xffffffffffffffff, 1),
    fl32(1.5, -2.5, 0.5, -0.0), fl32(float('nan'), float('inf'), -float('inf'), 3.4e38), fl32(2147483648.0, -2147483904.0, 4294967296.0, 1e-45), fl32(0.0, -0.0, 7.5, -7.5),
    fl32(2.5, 3.5, -2.5, 1e10), fl64(1.5, -2.5), fl64(float('nan'), float('inf')), fl64(-0.0, 0.0), fl64(2147483648.0, -2147483649.0), fl64(4294967296.0, 4503599627370495.5), fl64(-1.0, 0.99999),
    bytes([1, 2, 3, 4, 5, 6, 7, 8, 0, 0, 0, 0, 0, 0, 0, 0]), bytes([200, 100, 50, 25, 255, 0, 128, 127, 1, 17, 34, 51, 68, 85, 102, 119]),
]
def v128_build(lo, hi): return lg(lo) + b'\xfd' + u(0x12) + lg(hi) + b'\xfd' + u(0x1e) + b'\x01'
def build_simd():
    m = Mod(); cases = []
    for sub, n in sorted(simd_names.items()):
        fn = n.replace('.', '_')
        nv = 3 if n in TERN else (1 if n in UNARY or n in TO_I32 or n in SHIFT else 2)
        params = [I64] * (2 * nv) + ([I32] if n in SHIFT else [])
        body = b''
        for k in range(nv): body += v128_build(2 * k, 2 * k + 1)
        if n in SHIFT: body += lg(2 * nv)
        body += b'\xfd' + u(sub)
        if n in TO_I32:
            m.add(fn, params, [I32], body)
        else:
            # Ergebnis in Lokale 'v' ablegen und als 2 (oder 4) i64 zurueckgeben
            vl = len(params)
            fl = FLOATRES32(n) or FLOATRES64(n)
            ext = lambda lane, tl=vl: lg(tl) + b'\xfd' + u(0x1d) + bytes([lane])
            body += b'\x21' + u(vl)
            if fl:
                # NaN-Lanes maskieren: mask = (r eq r); out = r & mask
                eq = 0x41 if FLOATRES32(n) else 0x47
                body += lg(vl) + lg(vl) + b'\xfd' + u(eq) + b'\x21' + u(vl + 1)
                body += lg(vl) + lg(vl + 1) + b'\xfd' + u(0x4e) + b'\x21' + u(vl)
                body += ext(0) + ext(1) + ext(0, vl + 1) + ext(1, vl + 1)
                m.add(fn, params, [I64] * 4, body, [V128, V128])
            else:
                body += ext(0) + ext(1)
                m.add(fn, params, [I64] * 2, body, [V128])
        sh = [0, 1, 7, 8, 9, 15, 16, 31, 32, 33, 63, 64, 65, 255] if n in SHIFT else [None]
        pairs = [(a, b) for a in V128V for b in V128V] if nv == 2 else ([(a, None) for a in V128V] if nv == 1 else [(a, b) for a in V128V[:12] for b in V128V[4:12]])
        for pa, pb in pairs:
            if nv == 3:
                for c in V128V[:6] + V128V[10:12]:
                    for s_ in sh:
                        cases.append(' '.join([fn] + ['i64:%x' % x for x in struct.unpack('<2Q', pa) + struct.unpack('<2Q', pb) + struct.unpack('<2Q', c)]))
                continue
            vals = list(struct.unpack('<2Q', pa)) + (list(struct.unpack('<2Q', pb)) if pb is not None else [])
            for s_ in sh:
                cases.append(' '.join([fn] + ['i64:%x' % x for x in vals] + (['i32:%x' % s_] if s_ is not None else [])))
    return m, cases

if __name__ == '__main__':
    which = sys.argv[1]; out = sys.argv[2]
    m, cases = (build_numeric() if which == 'num' else build_simd())
    open(out + '.wasm', 'wb').write(m.bytes())
    open(out + '.cases', 'w').write('\n'.join(cases) + '\n')
    import json
    json.dump({n: [TN[r] for r in re] for n, _, _, re in m.exports}, open(out + '.types', 'w'))
    print(len(m.funcs), 'funcs', len(cases), 'cases')
