// SPDX-License-Identifier: MPL-2.0
// Copyright (c) 2026 Quadrat
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
// node run.js x.wasm x.cases  -> Ergebniszeilen (Referenz)
const fs = require('fs');
const bytes = fs.readFileSync(process.argv[2]);
const mod = new WebAssembly.Module(bytes);
const inst = new WebAssembly.Instance(mod, {});
const types = {};
const f32a = new Float32Array(1), u32a = new Uint32Array(f32a.buffer), f64a = new Float64Array(1), u64a = new BigUint64Array(f64a.buffer);
function hexs(v, w) { return v.toString(16).padStart(w, '0'); }
function fmt(t, v) {
  if (t === 'i32') return hexs(v >>> 0, 8);
  if (t === 'i64') return hexs(BigInt.asUintN(64, v), 16);
  if (t === 'f32') { if (v !== v) return 'nan'; f32a[0] = v; return hexs(u32a[0], 8); }
  f64a[0] = v; if (v !== v) return 'nan'; return hexs(u64a[0], 16);
}
const RT = JSON.parse(fs.readFileSync(process.argv[2].replace(/\.wasm$/, '.types'), 'utf8'));
const lines = fs.readFileSync(process.argv[3], 'utf8').split('\n').filter(x => x);
const out = [];
for (const ln of lines) {
  const p = ln.split(' '); const fn = inst.exports[p[0]];
  const args = p.slice(1).map(a => { const [t, h] = a.split(':'); const b = BigInt('0x' + h);
    if (t === 'i32') return Number(b) | 0; if (t === 'i64') return BigInt.asIntN(64, b);
    if (t === 'f32') { u32a[0] = Number(b); return f32a[0]; } u64a[0] = b; return f64a[0]; });
  let r; try { r = fn(...args); } catch (e) { out.push(ln + ' => TRAP'); continue; }
  const rt = RT[p[0]]; let res;
  if (Array.isArray(r)) res = r.map((x, i) => fmt(rt[i], x)); else res = [fmt(rt[0], r)];
  out.push(ln + ' => ' + res.join(' '));
}
process.stdout.write(out.join('\n') + '\n');
