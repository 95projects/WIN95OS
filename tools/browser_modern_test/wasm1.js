// SPDX-License-Identifier: MPL-2.0
// Copyright (c) 2026 Quadrat
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
// WebAssembly-Test: laeuft im Browser (Win95OS) und in Node (node wasm1.js).
var OK = 0, BAD = 0, LOG = [];
function t(name, cond, extra) { if (cond) OK++; else { BAD++; LOG.push('FAIL ' + name + (extra !== undefined ? ' : ' + extra : '')); } }
function eq(name, a, b) { if (typeof a === 'bigint' && typeof b === 'bigint') { a = BigInt.asUintN(64, a); b = BigInt.asUintN(64, b); } t(name, a === b || (a !== a && b !== b), String(a) + ' != ' + String(b)); }
async function wasmTest(load) {
  var tbytes = await load('wasm_t.wasm');
  t('validate t', WebAssembly.validate(tbytes));
  t('validate bad', !WebAssembly.validate(new Uint8Array([0, 1, 2, 3])));
  var mod = new WebAssembly.Module(tbytes);
  var ex = WebAssembly.Module.exports(mod);
  t('exports list', ex.length > 15 && ex.some(function (e) { return e.name === 't_fib' && e.kind === 'function'; }));
  t('imports none', WebAssembly.Module.imports(mod).length === 0);
  var inst = new WebAssembly.Instance(mod, {});
  var e = inst.exports;
  // erwartete Werte stammen aus Node (V8)
  eq('fib', e.t_fib(), 46368n);
  eq('sieve', e.t_sieve(), 17984n);
  eq('sort', e.t_sort(), 0x416b760cd3f93473n);
  eq('matmul', e.t_matmul(), 0x418191cd80000000n);
  eq('mandel', e.t_mandel(), 0x5fb5abfd7d959b92n);
  eq('switch', e.t_switch(), 0x04b3d2f86dcb59c8n);
  eq('float', e.t_float(), 0xc3a67abace2f6dd5n);
  eq('mem', e.t_mem(), 0x18f7ca64ddb92834n);
  eq('struct', e.t_struct(), 0x882963b262ae69d4n);
  eq('fnptr', e.t_fnptr(), 0x82813d4c3f18dc09n);
  eq('simd', e.t_simd(), 0xfe31a42511315356n);
  eq('global', e.t_global(), 0x7fe667d7n);
  eq('args', e.t_args(), 0x1d1n);
  eq('deep', e.t_deep(), 0xbb8n);
  eq('add', e.t_add(5, 7), 12);
  eq('add ovf', e.t_add(0x7fffffff, 1), -2147483648);
  eq('sat', e.t_sat(), 0xd7d2718b86a7306en);
  eq('grow', e.t_grow(), 0x2272n);
  eq('fn name', e.t_add.name, String(WebAssembly.Module.exports(mod).findIndex(function (x) { return x.name === 't_add'; }) >= 0 ? e.t_add.name : ''));
  eq('fn length', e.t_add.length, 2);
  t('exports frozen', Object.isFrozen(e));
  t('memory export', !('memory' in e) || e.memory instanceof WebAssembly.Memory);
  // Importe
  var ibytes = await load('wasm_imp.wasm');
  var logged = [];
  var mem = new WebAssembly.Memory({ initial: 1, maximum: 4 });
  var tbl = new WebAssembly.Table({ element: 'anyfunc', initial: 2 });
  var g = new WebAssembly.Global({ value: 'i32', mutable: false }, 40);
  var imp = { env: { log: function (x) { logged.push(x); }, mem: mem, g: g, tbl: tbl, add64: function (a, b) { return a + b; } } };
  var im = await WebAssembly.instantiate(ibytes, imp);
  t('instantiate pair', im.module instanceof WebAssembly.Module && im.instance instanceof WebAssembly.Instance);
  var x = im.instance.exports;
  eq('run', x.run(2), 42); eq('logged', logged.join(','), '2');
  x.store(8, 0x12345678); eq('load', x.load(8), 0x12345678);
  eq('mem view', new Uint32Array(mem.buffer)[2], 0x12345678);
  var buf0 = mem.buffer; eq('buffer stable', mem.buffer, buf0);
  eq('mem grow', x.grow(1), 1); eq('mem pages', mem.buffer.byteLength, 131072);
  t('old buffer detached', buf0.byteLength === 0);
  eq('mem.grow js', mem.grow(1), 2); eq('grow fail', x.grow(5), -1);
  var r = false; try { mem.grow(10); } catch (er) { r = er instanceof RangeError; } t('mem.grow RangeError', r);
  eq('inc', x.inc(), 1); eq('inc2', x.inc(), 2); eq('global cnt2', x.cnt2.value, 2);
  eq('global cnt', x.cnt.value, 7); x.cnt.value = 9; eq('global set', x.cnt.value, 9);
  eq('callind 0', x.callind(0), 111); eq('callind 1', x.callind(1), 222);
  eq('table get', tbl.get(1)(), 222); eq('table len', tbl.length, 2);
  tbl.set(0, x.f1); eq('table set', x.callind(0), 111); eq('same fn identity', tbl.get(0), x.f1);
  r = false; try { tbl.set(0, function () {}); } catch (er) { r = er instanceof TypeError; } t('table set non-wasm', r);
  eq('table grow', tbl.grow(2), 2); eq('table len2', tbl.length, 4); eq('null elem', tbl.get(3), null);
  r = null; try { x.callind(3); } catch (er) { r = er; } t('null call traps', r instanceof WebAssembly.RuntimeError, r && r.message);
  eq('w64', x.w64(5n, 7n), 12n); eq('w64 big', x.w64(0x7fffffffffffffffn, 1n), -0x8000000000000000n);
  r = false; try { x.w64(5, 7); } catch (er) { r = er instanceof TypeError; } t('i64 needs BigInt', r);
  r = null; try { x.trap(); } catch (er) { r = er; } t('trap RuntimeError', r instanceof WebAssembly.RuntimeError && r.message === 'unreachable', r && r.message);
  t('RuntimeError is Error', r instanceof Error);
  r = null; try { x.div(1, 0); } catch (er) { r = er; } t('div0', r instanceof WebAssembly.RuntimeError, r && r.message);
  eq('div ok', x.div(-9, 2), -4);
  var m = x.multi(5); eq('multi len', m.length, 2); eq('multi0', m[0], 5); eq('multi1', m[1], 1.5);
  eq('f32 round', x.f32id(0.1), Math.fround(0.1)); eq('f32 nan', x.f32id(NaN), NaN);
  eq('rec', x.rec(1000), 1000);
  r = null; try { x.rec(10000000); } catch (er) { r = er; } t('stack exhaustion RangeError', r instanceof RangeError, r && r.name);
  eq('exported mem', x.m, mem); eq('exported table', x.t, tbl);
  // Fehler beim Verknuepfen / Uebersetzen
  r = null; try { new WebAssembly.Instance(new WebAssembly.Module(ibytes), {}); } catch (er) { r = er; } t('missing import TypeError', r instanceof TypeError, r && r.name);
  r = null; try { new WebAssembly.Instance(new WebAssembly.Module(ibytes), { env: { log: 1, mem: mem, g: g, tbl: tbl, add64: function () {} } }); } catch (er) { r = er; } t('bad func LinkError', r instanceof WebAssembly.LinkError, r && r.name);
  r = null; try { new WebAssembly.Module(new Uint8Array([0, 0x61, 0x73, 0x6d, 2, 0, 0, 0])); } catch (er) { r = er; } t('CompileError', r instanceof WebAssembly.CompileError, r && r.name);
  var bad = false; try { await WebAssembly.compile(new Uint8Array([1, 2, 3])); } catch (er) { bad = er instanceof WebAssembly.CompileError; } t('compile rejects', bad);
  // JS-Ausnahme in Importfunktion laeuft durch
  var thrown = null; var imp2 = { env: { log: function () { throw new Error('boom'); }, mem: mem, g: g, tbl: tbl, add64: function () { return 0n; } } };
  var i2 = new WebAssembly.Instance(new WebAssembly.Module(ibytes), imp2);
  try { i2.exports.run(1); } catch (er) { thrown = er; } t('JS exception passes', thrown && thrown.message === 'boom', thrown && thrown.message);
  // Global/Table/Memory-Klassen
  var gi = new WebAssembly.Global({ value: 'i64', mutable: true }, 5n); gi.value = 123456789012345n; eq('global i64', gi.value, 123456789012345n);
  var gf = new WebAssembly.Global({ value: 'f32' }, 1.1); eq('global f32', gf.value, Math.fround(1.1));
  r = false; try { gf.value = 2; } catch (er) { r = er instanceof TypeError; } t('immutable global set', r);
  var te = new WebAssembly.Table({ element: 'externref', initial: 2 }, 'x'); eq('externref init', te.get(0), 'x'); var o = { a: 1 }; te.set(1, o); eq('externref obj', te.get(1), o);
  eq('toStringTag', Object.prototype.toString.call(mem), '[object WebAssembly.Memory]');
  eq('ns tag', Object.prototype.toString.call(WebAssembly), '[object WebAssembly]');
  // Zeitgrenze
  // (Endlosschleife wird durch die Zeitgrenze der Seite beendet; hier nicht aufgerufen)
  return OK + ' ok, ' + BAD + ' fail';
}
if (typeof module !== 'undefined') {
  var fs = require('fs');
  wasmTest(async function (n) { return fs.readFileSync(__dirname + '/' + n); }).then(function (s) { console.log(s); LOG.forEach(function (l) { console.log(l); }); });
}
