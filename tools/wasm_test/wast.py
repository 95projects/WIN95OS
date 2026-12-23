#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""Fuehrt .wast-Dateien der offiziellen WebAssembly-Testsuite gegen die eigene Engine (Treiber wastd) aus.
   Textmodule werden mit wasmtime.wat2wasm in Binaerform gebracht (nur als Werkzeug, die Engine selbst enthaelt keinen Fremdcode)."""
import sys, re, subprocess, struct, functools, os
import wasmtime

def tokenize(s):
    i = 0; n = len(s); out = []
    while i < n:
        c = s[i]
        if c in ' \t\r\n': i += 1
        elif c == ';' and s.startswith(';;', i):
            while i < n and s[i] != '\n': i += 1
        elif c == '(' and s.startswith('(;', i):
            d = 1; i += 2
            while d and i < n:
                if s.startswith('(;', i): d += 1; i += 2
                elif s.startswith(';)', i): d -= 1; i += 2
                else: i += 1
        elif c in '()': out.append(c); i += 1
        elif c == '"':
            j = i + 1
            while s[j] != '"':
                if s[j] == '\\': j += 1
                j += 1
            out.append(s[i:j + 1]); i = j + 1
        else:
            j = i
            while j < n and s[j] not in ' \t\r\n()"' and not s.startswith(';;', j): j += 1
            out.append(s[i:j]); i = j
    return out

def parse(tokens):
    pos = 0
    def node():
        nonlocal pos
        t = tokens[pos]
        if t == '(':
            pos += 1; lst = []
            while tokens[pos] != ')': lst.append(node())
            pos += 1; return lst
        pos += 1; return t
    res = []
    while pos < len(tokens): res.append(node())
    return res

def ser(x):
    return '(' + ' '.join(ser(y) for y in x) + ')' if isinstance(x, list) else x

def unstr(tok):
    """Wast-Zeichenkette -> bytes"""
    s = tok[1:-1]; out = bytearray(); i = 0
    while i < len(s):
        c = s[i]
        if c == '\\':
            i += 1; d = s[i]
            if d == 'n': out.append(10)
            elif d == 't': out.append(9)
            elif d == 'r': out.append(13)
            elif d == '"': out.append(34)
            elif d == "'": out.append(39)
            elif d == '\\': out.append(92)
            elif d == 'u':
                j = s.index('}', i); cp = int(s[i + 2:j], 16); out += chr(cp).encode('utf-8', 'surrogatepass'); i = j
            else: out.append(int(s[i:i + 2], 16)); i += 1
        else: out += c.encode('utf-8')
        i += 1
    return bytes(out)

@functools.lru_cache(maxsize=None)
def const_bytes(kind, text):
    if kind in ('f32', 'f64'):
        m = wasmtime.wat2wasm('(module (func (result %s) %s.const %s))' % (kind, kind, text))
        op = 0x43 if kind == 'f32' else 0x44; n = 4 if kind == 'f32' else 8
        k = m.index(bytes([op])); return bytes(m[k + 1:k + 1 + n])
    raise ValueError

def f_bits(kind, text):
    return int.from_bytes(const_bytes(kind, text), 'little')

def int_lit(t, bits):
    t = t.replace('_', '')
    v = int(t, 0) if not re.match(r'^[+-]?0[0-9]', t) else int(t, 10)
    return v & ((1 << bits) - 1)

@functools.lru_cache(maxsize=None)
def v128_bytes(text):
    m = wasmtime.wat2wasm('(module (func (result v128) v128.const %s))' % text)
    k = m.index(bytes([0xfd, 0x0c])); return bytes(m[k + 2:k + 18])

def val_of(c):
    """(i32.const 5) -> 'i32:5' (fuer Aufrufe)"""
    h = c[0]
    if h == 'i32.const': return 'i32:%x' % int_lit(c[1], 32)
    if h == 'i64.const': return 'i64:%x' % int_lit(c[1], 64)
    if h == 'f32.const': return 'f32:%x' % f_bits('f32', c[1])
    if h == 'f64.const': return 'f64:%x' % f_bits('f64', c[1])
    if h == 'v128.const':
        b = v128_bytes(' '.join(c[1:])); return 'v128:%032x' % int.from_bytes(b, 'little')
    if h == 'ref.null': return 'ref.null:' + c[1]
    if h == 'ref.extern': return 'ref.extern:%s' % c[1]
    if h == 'ref.func': return 'ref.func:1'
    raise ValueError(h)

def is_nan_pat(t): return t in ('nan:canonical', 'nan:arithmetic')

def match(exp, got):
    """exp: sexpr (i32.const ..), got: 'i32:5' """
    h = exp[0]; gk, _, gv = got.partition(':')
    if h in ('i32.const', 'i64.const'):
        return gk == h[:3] and int(gv, 16) == int_lit(exp[1], int(h[1:3]))
    if h in ('f32.const', 'f64.const'):
        bits = 32 if h[1:3] == '32' else 64
        if gk != h[:3]: return False
        g = int(gv, 16)
        if is_nan_pat(exp[1]): return nan_ok(exp[1], g, bits)
        return g == f_bits(h[:3], exp[1])
    if h == 'v128.const':
        if gk != 'v128': return False
        shape = exp[1]; g = bytes.fromhex(gv)[::-1]
        if shape in ('f32x4', 'f64x2') and any(is_nan_pat(x) for x in exp[2:]):
            w = 4 if shape == 'f32x4' else 8
            for i, x in enumerate(exp[2:]):
                lane = int.from_bytes(g[i * w:(i + 1) * w], 'little')
                if is_nan_pat(x):
                    if not nan_ok(x, lane, w * 8): return False
                else:
                    if lane != f_bits('f32' if w == 4 else 'f64', x): return False
            return True
        return g == v128_bytes(' '.join(exp[1:]))
    if h == 'ref.null': return got.startswith('ref.null')
    if h == 'ref.extern': return got == 'ref.extern:%s' % exp[1]
    if h == 'ref.func': return got.startswith('ref.func')
    return False

def nan_ok(pat, bits_val, w):
    if w == 32: exp_mask, frac, qbit = 0x7f800000, bits_val & 0x7fffff, 0x400000
    else: exp_mask, frac, qbit = 0x7ff0000000000000, bits_val & 0xfffffffffffff, 0x8000000000000
    if (bits_val & exp_mask) != exp_mask or frac == 0: return False
    if pat == 'nan:canonical': return frac == qbit
    return bool(frac & qbit)

class Drv:
    def __init__(self):
        self.p = subprocess.Popen(['/tmp/wastd'], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
    def ask(self, line):
        self.p.stdin.write(line + '\n'); self.p.stdin.flush()
        r = self.p.stdout.readline()
        if not r: raise RuntimeError('Treiber abgestuerzt bei: ' + line[:100])
        return r.rstrip('\n')

def module_bytes(m):
    """(module ...) -> bytes oder None (nicht unterstuetzte Form)"""
    rest = m[1:]
    if rest and isinstance(rest[0], str) and rest[0].startswith('$'): rest = rest[1:]
    if rest and rest[0] == 'binary': return b''.join(unstr(t) for t in rest[1:])
    if rest and rest[0] == 'quote': text = '(module ' + ' '.join(unstr(t).decode('utf-8', 'surrogateescape') for t in rest[1:]) + ')'; return wasmtime.wat2wasm(text)
    if rest and rest[0] in ('definition', 'instance'): return None
    return wasmtime.wat2wasm(ser(m))

def run(path, verbose=False):
    d = Drv(); toks = tokenize(open(path, encoding='utf-8').read()); cmds = parse(toks)
    names = {}; last = None; stats = dict(ok=0, fail=0, skip=0); fails = []
    def fail(msg, c): stats['fail'] += 1; fails.append(msg)
    class Skip(Exception): pass
    def inst_of(name):
        r = names.get(name) if name else last
        if r is None: raise Skip()
        return r
    for c in cmds:
        h = c[0]
        try:
            if h == 'module':
                b = module_bytes(c)
                if b is None: stats['skip'] += 1; continue
                r = d.ask('MODULE ' + b.hex())
                if r.startswith('OK'):
                    last = int(r.split()[1]); nm = c[1] if len(c) > 1 and isinstance(c[1], str) and c[1].startswith('$') else None
                    if nm: names[nm] = last
                    stats['ok'] += 1
                else: last = None; fail('module: ' + r[:160], c)
            elif h == 'register':
                nm = c[2] if len(c) > 2 else None
                d.ask('REGISTER %d %s' % (inst_of(nm), 'x' + unstr(c[1]).hex())); stats['ok'] += 1
            elif h in ('assert_return', 'assert_trap', 'assert_exhaustion') and isinstance(c[1], list) and c[1][0] in ('invoke', 'get'):
                a = c[1]
                if a[0] == 'invoke':
                    k = 1; mod = None
                    if isinstance(a[1], str) and a[1].startswith('$'): mod = a[1]; k = 2
                    fn = unstr(a[k]).decode('utf-8', 'surrogateescape'); args = [val_of(x) for x in a[k + 1:]]
                    r = d.ask('INVOKE %d %s %s' % (inst_of(mod), 'x' + fn.encode('utf-8', 'surrogateescape').hex(), ' '.join(args)))
                else:
                    k = 1; mod = None
                    if isinstance(a[1], str) and a[1].startswith('$'): mod = a[1]; k = 2
                    r = d.ask('GET %d %s' % (inst_of(mod), 'x' + unstr(a[k]).hex()))
                if h == 'assert_return':
                    if not r.startswith('OK'): fail('%s => %s' % (ser(c)[:200], r[:120]), c); continue
                    got = r.split()[1:]; exp = c[2:]
                    if len(got) != len(exp) or not all(match(e, g) for e, g in zip(exp, got)): fail('%s => %s' % (ser(c)[:200], r[:160]), c)
                    else: stats['ok'] += 1
                else:
                    if r.startswith('TRAP'): stats['ok'] += 1
                    else: fail('expected trap: %s => %s' % (ser(c)[:200], r[:120]), c)
            elif h == 'assert_return' or h == 'assert_trap' and isinstance(c[1], list) and c[1][0] == 'module':
                if h == 'assert_trap':
                    b = module_bytes(c[1]); r = d.ask('MODULE ' + b.hex())
                    if r.startswith('ERR trap'): stats['ok'] += 1
                    else: fail('assert_trap module: ' + r[:120], c)
                else: stats['skip'] += 1
            elif h in ('assert_invalid', 'assert_malformed'):
                m = c[1]
                if m[0] != 'module': stats['skip'] += 1; continue
                rest = m[1:]
                if rest and isinstance(rest[0], str) and rest[0].startswith('$'): rest = rest[1:]
                if rest and rest[0] == 'quote': stats['skip'] += 1; continue
                b = module_bytes(m)
                if b is None: stats['skip'] += 1; continue
                r = d.ask('VALIDATE ' + b.hex())
                if r.startswith('ERR compile'): stats['ok'] += 1
                else: fail('%s accepted: %s' % (h, ser(c)[:200]), c)
            elif h == 'assert_unlinkable':
                b = module_bytes(c[1]); r = d.ask('MODULE ' + b.hex())
                if r.startswith('ERR link') or r.startswith('ERR compile'): stats['ok'] += 1
                else: fail('assert_unlinkable accepted: ' + r[:100], c)
            elif h == 'invoke':
                a = c; k = 1; mod = None
                if isinstance(a[1], str) and a[1].startswith('$'): mod = a[1]; k = 2
                r = d.ask('INVOKE %d %s %s' % (inst_of(mod), 'x' + unstr(a[k]).hex(), ' '.join(val_of(x) for x in a[k + 1:])))
                stats['ok'] += 1
            else: stats['skip'] += 1
        except Skip:
            stats['skip'] += 1
        except Exception as e:
            stats['fail'] += 1; fails.append('EXC %s: %s' % (type(e).__name__, str(e)[:160]))
            if 'abgestuerzt' in str(e): break
    d.p.stdin.close(); d.p.wait()
    return stats, fails

if __name__ == '__main__':
    tot = dict(ok=0, fail=0, skip=0)
    for p in sys.argv[1:]:
        if p == '-v': continue
        s, f = run(p)
        print('%-40s ok=%-5d fail=%-4d skip=%d' % (os.path.basename(p), s['ok'], s['fail'], s['skip']))
        for x in f[:int(os.environ.get('SHOW', '3'))]: print('    ', x)
        for k in tot: tot[k] += s[k]
    print('TOTAL', tot)
