// SPDX-License-Identifier: MPL-2.0
// Copyright (c) 2026 Quadrat
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
/* ───────── Web Audio (Etappe 3): Graph in JavaScript, Ausgabe ueber D.wa -> webaudio.c -> Mischer. Siehe BROWSER_STATUS.md ─────────
   Rechenweise wie im Standard: Bloecke zu 128 Frames, Knoten werden vom Ziel aus abgerufen (pull), AudioParam-Automation sampleweise (a-rate)
   bzw. einmal je Block (k-rate). Grenzen: kein AudioWorklet, kein HRTF (Panner = equalpower), Faltung gekuerzt auf 2048 Samples,
   decodeAudioData: WAV, Opus, AAC, MP3 (kein Vorbis/FLAC), createMediaElementSource liefert Stille und stummschaltet das Element nicht. */
{
const Q = 128, TAU = 2 * Math.PI;
const dexc = (m, n) => new DOMException(m, n);
const rangeErr = m => new RangeError(m);
const zahl = (v, d) => { v = +v; return v === v ? v : d; };
const endlich = (v, was) => { v = +v; if (!isFinite(v)) throw new TypeError('The provided float value is non-finite' + (was ? ' (' + was + ')' : '') + '.'); return v; };
const nf = (n, c) => { if (!(n in G)) exp(n, c); return G[n]; };
const klampf = (x, a, b) => x < a ? a : (x > b ? b : x);

/* ---------- FFT ---------- */
const fft = (re, im) => {
  const n = re.length;
  for (let i = 1, j = 0; i < n; i++) { let bit = n >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) { let t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; } }
  for (let len = 2; len <= n; len <<= 1) {
    const w = -TAU / len, wr = Math.cos(w), wi = Math.sin(w), h = len >> 1;
    for (let i = 0; i < n; i += len) { let cr = 1, ci = 0; for (let k = 0; k < h; k++) { const a = i + k, b = a + h, xr = re[b] * cr - im[b] * ci, xi = re[b] * ci + im[b] * cr; re[b] = re[a] - xr; im[b] = im[a] - xi; re[a] += xr; im[a] += xi; const t = cr * wr - ci * wi; ci = cr * wi + ci * wr; cr = t; } }
  }
};

/* ---------- AudioBuffer ---------- */
class AudioBuffer {
  constructor(o) {
    if (!o || typeof o !== 'object') throw new TypeError('Failed to construct \'AudioBuffer\': 1 argument required, but only 0 present.');
    const ch = o.numberOfChannels === undefined ? 1 : o.numberOfChannels | 0, len = o.length | 0, sr = +o.sampleRate;
    if (ch < 1 || ch > 32) throw dexc('The number of channels provided (' + ch + ') is outside the range [1, 32].', 'NotSupportedError');
    if (len < 1) throw dexc('The number of frames provided (' + len + ') is less than or equal to the minimum bound (0).', 'NotSupportedError');
    if (!(sr >= 3000 && sr <= 768000)) throw dexc('The sample rate provided (' + sr + ') is outside the range [3000, 768000].', 'NotSupportedError');
    Object.defineProperty(this, '_c', { value: Array.from({ length: ch }, () => new Float32Array(len)) });
    Object.defineProperty(this, '_sr', { value: sr });
  }
  get sampleRate() { return this._sr; } get length() { return this._c[0].length; } get duration() { return this._c[0].length / this._sr; } get numberOfChannels() { return this._c.length; }
  getChannelData(i) { i = i | 0; if (i < 0 || i >= this._c.length) throw dexc('channel index (' + i + ') exceeds number of channels (' + this._c.length + ')', 'IndexSizeError'); return this._c[i]; }
  copyFromChannel(dst, ch, start) { const s = this.getChannelData(ch), o = start | 0; for (let i = 0; i < dst.length && o + i < s.length; i++) dst[i] = s[o + i]; }
  copyToChannel(src, ch, start) { const d = this.getChannelData(ch), o = start | 0; for (let i = 0; i < src.length && o + i < d.length; i++) d[o + i] = src[i]; }
}
nf('AudioBuffer', AudioBuffer);

/* ---------- AudioParam ---------- */
class AudioParam {
  constructor(ctx, name, def, min, max, rate) {
    Object.defineProperty(this, '_x', { value: { ctx, v: def, init: def, ev: [], ins: [], rate: rate || 'a-rate', fixed: !!(rate && rate.fixed) } });
    this._n = name; this._d = def; this._mn = min; this._mx = max;
    if (rate && rate.fixed) this._x.rate = rate.fixed;
  }
  get defaultValue() { return this._d; } get minValue() { return this._mn; } get maxValue() { return this._mx; }
  get automationRate() { return this._x.rate; } set automationRate(v) { v = S(v); if (this._x.fixed) { if (v !== this._x.rate) throw dexc('automationRate cannot be changed', 'InvalidStateError'); return; } if (v === 'a-rate' || v === 'k-rate') this._x.rate = v; }
  get value() { const x = this._x; return x.ev.length ? this._at(x.ctx.currentTime) : x.v; }
  set value(v) { const x = this._x; v = endlich(v); x.v = v; if (x.ev.length) this.setValueAtTime(v, x.ctx.currentTime); else x.init = v; }
  _ins(e) { const x = this._x, i = x.ev.findIndex(k => k.t > e.t); if (i < 0) x.ev.push(e); else x.ev.splice(i, 0, e); return this; }
  _chk(v, t) { endlich(v); t = endlich(t); if (t < 0) throw rangeErr('The provided time (' + t + ') is negative.'); return t; }
  setValueAtTime(v, t) { t = this._chk(v, t); return this._ins({ k: 'set', t, v: +v }); }
  linearRampToValueAtTime(v, t) { t = this._chk(v, t); return this._ins({ k: 'lin', t, v: +v }); }
  exponentialRampToValueAtTime(v, t) { t = this._chk(v, t); if (+v === 0) throw rangeErr('The float target value provided (0) should not be in the range (-1e-45, 1e-45).'); return this._ins({ k: 'exp', t, v: +v }); }
  setTargetAtTime(v, t, tc) { t = this._chk(v, t); tc = endlich(tc); if (tc < 0) throw rangeErr('The time constant provided is negative.'); return this._ins({ k: 'tgt', t, v: +v, tc }); }
  setValueCurveAtTime(vals, t, d) { t = this._chk(0, t); d = endlich(d); if (!(d > 0)) throw rangeErr('The curve duration provided (' + d + ') should be strictly positive.'); const a = Float32Array.from(vals); if (a.length < 2) throw dexc('The curve length provided (' + a.length + ') is less than the minimum bound (2).', 'InvalidStateError'); return this._ins({ k: 'crv', t, d, a }); }
  cancelScheduledValues(t) { t = this._chk(0, t); const x = this._x; x.ev = x.ev.filter(e => e.t < t); return this; }
  cancelAndHoldAtTime(t) { t = this._chk(0, t); const x = this._x, v = this._at(t); x.ev = x.ev.filter(e => e.t < t); x.ev.push({ k: 'set', t, v }); return this; }
  _end(i, n) {   /* Wert direkt nach Ereignis i (nur Ereignisse < n zaehlen) */
    const e = this._x.ev[i];
    if (e.k === 'tgt') return this._eval(e.t, i);
    if (e.k === 'crv') return e.a[e.a.length - 1];
    return e.v;
  }
  _eval(t, n) {
    const x = this._x, ev = x.ev;
    let i = -1; for (let k = 0; k < n; k++) { if (ev[k].t <= t) i = k; else break; }
    const nx = i + 1 < n ? ev[i + 1] : null;
    const ramp = (tS, vS) => {
      if (!nx || (nx.k !== 'lin' && nx.k !== 'exp')) return undefined;
      if (nx.t <= tS) return nx.v;
      const f = (t - tS) / (nx.t - tS);
      if (nx.k === 'lin') return vS + (nx.v - vS) * f;
      if (vS === 0 || (vS < 0) !== (nx.v < 0)) return vS;
      return vS * Math.pow(nx.v / vS, f);
    };
    if (i < 0) { const r = ramp(0, x.init); return r === undefined ? x.init : r; }
    const e = ev[i];
    if (e.k === 'crv') {
      if (t < e.t + e.d) { const p = (t - e.t) / e.d * (e.a.length - 1), k = Math.floor(p); return e.a[k] + (e.a[Math.min(k + 1, e.a.length - 1)] - e.a[k]) * (p - k); }
      const r = ramp(e.t + e.d, e.a[e.a.length - 1]); return r === undefined ? e.a[e.a.length - 1] : r;
    }
    const vS = this._end(i, n);
    const r = ramp(e.t, vS);
    if (r !== undefined) return r;
    if (e.k === 'tgt') return e.v + (vS - e.v) * Math.exp(-(t - e.t) / (e.tc || 1e-12));
    return vS;
  }
  _at(t) { return this._eval(t, this._x.ev.length); }
  /* einen Block (Q Frames) ab Frame f0 in buf schreiben; Rueckgabe true, wenn der Block konstant ist */
  _fill(buf, f0, sr) {
    const x = this._x, ev = x.ev; let konst = true;
    if (!ev.length) buf.fill(x.v);
    else if (x.rate === 'k-rate') buf.fill(this._at(f0 / sr));
    else {
      const t0 = f0 / sr, t1 = (f0 + Q - 1) / sr; let i = -1; for (let k = 0; k < ev.length; k++) { if (ev[k].t <= t0) i = k; else break; }
      const nx = i + 1 < ev.length ? ev[i + 1] : null, vorher = i < 0 ? null : ev[i];
      const ruhig = (!vorher || vorher.k === 'set' || vorher.k === 'lin' || vorher.k === 'exp') && (!nx || (nx.k === 'set' && nx.t > t1));
      if (ruhig) buf.fill(this._at(t0)); else { for (let k = 0; k < Q; k++) buf[k] = this._at((f0 + k) / sr); konst = false; }
    }
    if (x.ins.length) {
      const c = x.ctx; konst = false;
      for (const s of x.ins) { s.n._run(); const ch = s.n._outs[s.o]; if (!ch || !ch.length) continue; const m = ch.length === 1 ? ch[0] : null; for (let i = 0; i < Q; i++) { let a = 0; for (let k = 0; k < ch.length; k++) a += ch[k][i]; buf[i] += m ? a : a / ch.length * (ch.length === 2 ? 1 : 1); } }
    }
    return konst;
  }
}
nf('AudioParam', AudioParam);

/* ---------- AudioNode ---------- */
const mischen = (quelle, nach) => {   /* quelle: Array von Kanalpuffern -> auf nach.length Kanaele addieren (speakers) */
  const s = quelle.length, d = nach.length;
  if (s === d) { for (let c = 0; c < d; c++) { const a = quelle[c], b = nach[c]; for (let i = 0; i < Q; i++) b[i] += a[i]; } return; }
  if (s === 1) { for (let c = 0; c < Math.min(d, 2); c++) { const a = quelle[0], b = nach[c]; for (let i = 0; i < Q; i++) b[i] += a[i]; } return; }
  if (d === 1) { const b = nach[0]; if (s === 2) for (let i = 0; i < Q; i++) b[i] += 0.5 * (quelle[0][i] + quelle[1][i]); else if (s === 4) for (let i = 0; i < Q; i++) b[i] += 0.25 * (quelle[0][i] + quelle[1][i] + quelle[2][i] + quelle[3][i]); else if (s === 6) for (let i = 0; i < Q; i++) b[i] += Math.SQRT1_2 * (quelle[0][i] + quelle[1][i]) + quelle[2][i] + 0.5 * (quelle[4][i] + quelle[5][i]); else for (let i = 0; i < Q; i++) b[i] += quelle[0][i]; return; }
  if (d === 2 && s === 4) { for (let i = 0; i < Q; i++) { nach[0][i] += 0.5 * (quelle[0][i] + quelle[2][i]); nach[1][i] += 0.5 * (quelle[1][i] + quelle[3][i]); } return; }
  if (d === 2 && s === 6) { for (let i = 0; i < Q; i++) { const mi = Math.SQRT1_2 * quelle[2][i]; nach[0][i] += quelle[0][i] + mi + Math.SQRT1_2 * quelle[4][i]; nach[1][i] += quelle[1][i] + mi + Math.SQRT1_2 * quelle[5][i]; } return; }
  for (let c = 0; c < Math.min(s, d); c++) { const a = quelle[c], b = nach[c]; for (let i = 0; i < Q; i++) b[i] += a[i]; }
};
const puffer = n => Array.from({ length: n }, () => new Float32Array(Q));
class AudioNode extends EventTarget {
  constructor(ctx, nIn, nOut, o) {
    super();
    if (!(ctx instanceof BaseAudioContext)) throw new TypeError('Failed to construct \'' + (new.target ? new.target.name : 'AudioNode') + '\': parameter 1 is not of type \'BaseAudioContext\'.');
    Object.defineProperty(this, '_x', { value: { ctx, nIn, nOut, ins: Array.from({ length: nIn }, () => []), outs: Array.from({ length: nOut }, () => []), ep: -1, busy: false, cc: 2, ccm: 'max', ci: 'speakers', o: [], params: [] } });
    this._x.o = puffer(0);
    Object.defineProperty(this, '_outs', { get: () => this._x.o, configurable: true });
    this._ausgaenge(1);
    if (o) { if (o.channelCount !== undefined) this.channelCount = o.channelCount; if (o.channelCountMode !== undefined) this.channelCountMode = o.channelCountMode; if (o.channelInterpretation !== undefined) this.channelInterpretation = o.channelInterpretation; }
  }
  _ausgaenge(n) { const x = this._x; x.o = Array.from({ length: x.nOut }, (_, k) => (x.o[k] && x.o[k].length === n) ? x.o[k] : puffer(n)); }
  _param(name, def, min, max, rate) { const p = new AudioParam(this._x.ctx, name, def, min === undefined ? -3.4028234663852886e38 : min, max === undefined ? 3.4028234663852886e38 : max, rate); this._x.params.push(p); return p; }
  get context() { return this._x.ctx; } get numberOfInputs() { return this._x.nIn; } get numberOfOutputs() { return this._x.nOut; }
  get channelCount() { return this._x.cc; } set channelCount(v) { v = v | 0; if (v < 1 || v > 32) throw dexc('The channel count provided (' + v + ') is outside the range [1, 32].', 'NotSupportedError'); this._x.cc = v; }
  get channelCountMode() { return this._x.ccm; } set channelCountMode(v) { v = S(v); if (v === 'max' || v === 'clamped-max' || v === 'explicit') this._x.ccm = v; }
  get channelInterpretation() { return this._x.ci; } set channelInterpretation(v) { v = S(v); if (v === 'speakers' || v === 'discrete') this._x.ci = v; }
  connect(ziel, out = 0, inp = 0) {
    const x = this._x; out = out | 0; inp = inp | 0;
    if (ziel instanceof AudioParam) {
      if (out >= x.nOut) throw dexc('output index (' + out + ') exceeds number of outputs (' + x.nOut + ').', 'IndexSizeError');
      if (ziel._x.ctx !== x.ctx) throw dexc('Cannot connect to an AudioParam belonging to a different BaseAudioContext.', 'InvalidAccessError');
      if (!ziel._x.ins.some(s => s.n === this && s.o === out)) ziel._x.ins.push({ n: this, o: out });
      (x.pc || (x.pc = [])).push(ziel);
      return undefined;
    }
    if (!(ziel instanceof AudioNode)) throw new TypeError('Failed to execute \'connect\' on \'AudioNode\': Overload resolution failed.');
    if (ziel._x.ctx !== x.ctx) throw dexc('Cannot connect to a destination belonging to a different BaseAudioContext.', 'InvalidAccessError');
    if (out >= x.nOut) throw dexc('output index (' + out + ') exceeds number of outputs (' + x.nOut + ').', 'IndexSizeError');
    if (inp >= ziel._x.nIn) throw dexc('input index (' + inp + ') exceeds number of inputs (' + ziel._x.nIn + ').', 'IndexSizeError');
    if (!ziel._x.ins[inp].some(s => s.n === this && s.o === out)) { ziel._x.ins[inp].push({ n: this, o: out }); x.outs[out].push({ n: ziel, i: inp }); }
    return ziel;
  }
  disconnect(ziel, out, inp) {
    const x = this._x;
    const weg = (z, o, i) => { for (let k = 0; k < z._x.nIn; k++) if (i === undefined || i === k) z._x.ins[k] = z._x.ins[k].filter(s => !(s.n === this && (o === undefined || s.o === o))); };
    if (ziel === undefined) { for (const l of x.outs) for (const c of l) weg(c.n, undefined, undefined); for (const l of x.outs) l.length = 0; for (const c of x.pc || []) c._x.ins = c._x.ins.filter(s => s.n !== this); x.pc = []; return; }
    if (typeof ziel === 'number') { for (const c of x.outs[ziel] || []) weg(c.n, ziel, undefined); if (x.outs[ziel]) x.outs[ziel].length = 0; return; }
    if (ziel instanceof AudioParam) { ziel._x.ins = ziel._x.ins.filter(s => !(s.n === this && (out === undefined || s.o === out))); return; }
    weg(ziel, out, inp); for (let o = 0; o < x.nOut; o++) x.outs[o] = x.outs[o].filter(c => !(c.n === ziel && (out === undefined || o === out) && (inp === undefined || c.i === inp)));
  }
  /* Eingang k mischen: Rueckgabe Array von Kanalpuffern */
  _eingang(k) {
    const x = this._x, quellen = x.ins[k]; let n = 0;
    for (const s of quellen) { s.n._run(); const c = s.n._x.o[s.o]; if (c && c.length > n) n = c.length; }
    let z; if (x.ccm === 'explicit') z = x.cc; else if (x.ccm === 'clamped-max') z = Math.min(Math.max(n, 1), x.cc); else z = Math.max(n, 1);
    const buf = this._ein && this._ein[k] && this._ein[k].length === z ? this._ein[k] : ((this._ein = this._ein || [])[k] = puffer(z));
    for (const c of buf) c.fill(0);
    for (const s of quellen) { const c = s.n._x.o[s.o]; if (!c || !c.length) continue; if (x.ci === 'discrete') { for (let ch = 0; ch < Math.min(z, c.length); ch++) for (let i = 0; i < Q; i++) buf[ch][i] += c[ch][i]; } else mischen(c, buf); }
    return buf;
  }
  _run() {
    const x = this._x, c = x.ctx;
    if (x.ep === c._ep) return;
    x.ep = c._ep; x.busy = true;
    try { const ins = []; for (let k = 0; k < x.nIn; k++) ins.push(this._eingang(k)); this._proc(ins, c._rf, c.sampleRate); } finally { x.busy = false; }
  }
  _proc() { }
}
nf('AudioNode', AudioNode);

/* Hilfen fuer Konstruktoroptionen */
const optionen = (n, o) => { if (!o) return; for (const k of Object.keys(o)) { if (o[k] === undefined) continue; const d = n[k]; if (d instanceof AudioParam) d.value = o[k]; else if (k in n) n[k] = o[k]; } };

class AudioDestinationNode extends AudioNode {
  constructor(ctx, kan) { super(ctx, 1, 0); this._x.cc = kan; this._x.ccm = 'explicit'; this._x.o = []; }
  get maxChannelCount() { return this._x.ctx._kan; }
  _proc(ins) { this._last = ins[0]; }
}
class AudioScheduledSourceNode extends AudioNode {
  constructor(ctx, nIn, nOut, o) { super(ctx, nIn, nOut, o); const x = this._x; x.start = -1; x.stop = -1; x.fertig = false; this.onended = null; }
  start(when = 0) { const x = this._x; if (x.start >= 0 || x.started) throw dexc('cannot call start more than once.', 'InvalidStateError'); when = endlich(when); if (when < 0) throw rangeErr('The start time provided (' + when + ') is negative.'); x.started = true; x.start = when; x.ctx._lebend.add(this); }
  stop(when = 0) { const x = this._x; if (!x.started) throw dexc('cannot call stop without calling start first.', 'InvalidStateError'); when = endlich(when); if (when < 0) throw rangeErr('The stop time provided (' + when + ') is negative.'); x.stop = when; }
  _ende() { const x = this._x; if (x.fertig) return; x.fertig = true; x.ctx._lebend.delete(this); const ev = new Event('ended'); const c = x.ctx; c._spaeter(() => { try { this.dispatchEvent(ev); if (typeof this.onended === 'function') this.onended(ev); } catch (e) { report(e); } }); }
  /* aktive Frames dieses Blocks: [von, bis) relativ zum Blockanfang, oder null */
  _aktiv(f0, sr) {
    const x = this._x; if (!x.started || x.fertig) return null;
    const s = Math.ceil(x.start * sr - 1e-9), e = x.stop >= 0 ? Math.ceil(x.stop * sr - 1e-9) : Infinity;
    if (f0 + Q <= s) return null;
    const von = Math.max(0, s - f0), bis = Math.min(Q, e - f0);
    if (bis <= 0 && e !== Infinity) { this._ende(); return null; }
    return [von, bis, s, e];
  }
}
for (const [n, c] of [['AudioDestinationNode', AudioDestinationNode], ['AudioScheduledSourceNode', AudioScheduledSourceNode]]) nf(n, c);

/* ---------- Gain ---------- */
class GainNode extends AudioNode {
  constructor(ctx, o) { super(ctx, 1, 1); this._g = this._param('gain', 1); this._gb = new Float32Array(Q); optionen(this, o); }
  get gain() { return this._g; }
  _proc(ins, f0, sr) {
    const a = ins[0], x = this._x; this._ausgaenge(a.length); const o = x.o[0]; const k = this._g._fill(this._gb, f0, sr), g = this._gb;
    for (let c = 0; c < a.length; c++) { const s = a[c], d = o[c]; for (let i = 0; i < Q; i++) d[i] = s[i] * g[i]; }
  }
}
/* ---------- Oszillator ---------- */
const tabellen = new Map();
const TAB = 2048;
const HSTUFEN = [1, 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64, 96, 128, 192, 256];   /* Oberwellenzahl wird gestuft, damit wenige Tabellen entstehen */
const wellentabelle = (typ, h) => {
  { let q = 1; for (const s of HSTUFEN) if (s <= h) q = s; h = q; }
  const key = typ + ':' + h; let t = tabellen.get(key); if (t) return t;
  t = new Float32Array(TAB);
  for (let k = 1; k <= h; k++) {
    let a = 0; if (typ === 'square') a = (k & 1) ? 4 / (Math.PI * k) : 0; else if (typ === 'sawtooth') a = 2 / (Math.PI * k) * ((k & 1) ? 1 : -1) * -1; else if (typ === 'triangle') a = (k & 1) ? 8 / (Math.PI * Math.PI * k * k) * (((k - 1) / 2) & 1 ? -1 : 1) : 0;
    if (!a) continue; for (let i = 0; i < TAB; i++) t[i] += a * Math.sin(TAU * k * i / TAB);
  }
  if (typ === 'sawtooth') for (let i = 0; i < TAB; i++) t[i] = -t[i];
  tabellen.set(key, t); return t;
};
class PeriodicWave {
  constructor(ctx, o) {
    o = o || {}; const re = o.real ? Array.from(o.real) : null, im = o.imag ? Array.from(o.imag) : null;
    if (!re && !im) { Object.defineProperty(this, '_t', { value: wellentabelle('sine', 1) }); return; }
    if ((re && im && re.length !== im.length) || (re || im).length < 2) throw dexc('real and imag must have the same length (>= 2)', 'IndexSizeError');
    const n = (re || im).length, t = new Float32Array(TAB);
    for (let k = 1; k < n; k++) { const a = re ? re[k] : 0, b = im ? im[k] : 0; for (let i = 0; i < TAB; i++) t[i] += a * Math.cos(TAU * k * i / TAB) + b * Math.sin(TAU * k * i / TAB); }
    if (!o.disableNormalization) { let m = 0; for (let i = 0; i < TAB; i++) m = Math.max(m, Math.abs(t[i])); if (m > 0) for (let i = 0; i < TAB; i++) t[i] /= m; }
    Object.defineProperty(this, '_t', { value: t });
  }
}
class OscillatorNode extends AudioScheduledSourceNode {
  constructor(ctx, o) { super(ctx, 0, 1); this._f = this._param('frequency', 440, -ctx.sampleRate / 2, ctx.sampleRate / 2); this._dt = this._param('detune', 0, -153600, 153600); this._typ = 'sine'; this._ph = 0; this._fb = new Float32Array(Q); this._db = new Float32Array(Q); this._pw = null; if (o && o.periodicWave) { this.setPeriodicWave(o.periodicWave); delete o.periodicWave; if (o.type) delete o.type; } optionen(this, o); }
  get frequency() { return this._f; } get detune() { return this._dt; }
  get type() { return this._typ; } set type(v) { v = S(v); if (['sine', 'square', 'sawtooth', 'triangle'].includes(v)) { this._typ = v; this._pw = null; } else if (v === 'custom') throw dexc('\'type\' cannot be set directly to \'custom\'.  Use setPeriodicWave() to create a custom Oscillator type.', 'InvalidStateError'); }
  setPeriodicWave(w) { if (!(w instanceof PeriodicWave)) throw new TypeError('Failed to execute \'setPeriodicWave\' on \'OscillatorNode\': parameter 1 is not of type \'PeriodicWave\'.'); this._pw = w; this._typ = 'custom'; }
  _proc(ins, f0, sr) {
    const o = this._x.o[0][0]; o.fill(0); const ak = this._aktiv(f0, sr); if (!ak) return;
    this._f._fill(this._fb, f0, sr); this._dt._fill(this._db, f0, sr);
    const typ = this._typ, fb = this._fb, db = this._db; let ph = this._ph;
    if (typ === 'sine') {
      for (let i = ak[0]; i < ak[1]; i++) { o[i] = Math.sin(TAU * ph); ph += (db[i] ? fb[i] * Math.pow(2, db[i] / 1200) : fb[i]) / sr; ph -= Math.floor(ph); }
    } else {
      const f0b = Math.abs(fb[ak[0]] * (db[ak[0]] ? Math.pow(2, db[ak[0]] / 1200) : 1));   /* Wellentabelle einmal je Block (bandbegrenzt fuer die Anfangsfrequenz) */
      const tab = this._pw ? this._pw._t : wellentabelle(typ, Math.max(1, Math.min(256, Math.floor(sr / 2 / Math.max(f0b, 1)))));
      for (let i = ak[0]; i < ak[1]; i++) { const p = ph * TAB, k = p | 0, fr = p - k; o[i] = tab[k] + (tab[k + 1 === TAB ? 0 : k + 1] - tab[k]) * fr; ph += (db[i] ? fb[i] * Math.pow(2, db[i] / 1200) : fb[i]) / sr; ph -= Math.floor(ph); }
    }
    this._ph = ph;
    if (ak[3] <= f0 + Q) this._ende();
  }
}
/* ---------- AudioBufferSource ---------- */
class AudioBufferSourceNode extends AudioScheduledSourceNode {
  constructor(ctx, o) { super(ctx, 0, 1); this._rate = this._param('playbackRate', 1); this._dt = this._param('detune', 0); this._buf = null; this.loop = false; this.loopStart = 0; this.loopEnd = 0; this._pos = 0; this._off = 0; this._dur = -1; this._rb = new Float32Array(Q); this._db = new Float32Array(Q); this._gestartet = false; if (o && o.buffer) { this.buffer = o.buffer; delete o.buffer; } optionen(this, o); }
  get playbackRate() { return this._rate; } get detune() { return this._dt; }
  get buffer() { return this._buf; } set buffer(b) { if (b !== null && !(b instanceof AudioBuffer)) throw new TypeError('Failed to set the \'buffer\' property on \'AudioBufferSourceNode\': The provided value is not of type \'AudioBuffer\'.'); if (this._buf && b) throw dexc('Cannot set buffer to non-null after it has been already been set to a non-null buffer', 'InvalidStateError'); this._buf = b; }
  start(when = 0, offset = 0, duration) { super.start(when); this._off = Math.max(0, endlich(offset)); this._dur = duration === undefined ? -1 : endlich(duration); }
  _proc(ins, f0, sr) {
    const b = this._buf, x = this._x;
    const nk = b ? b.numberOfChannels : 1; this._ausgaenge(nk); const o = x.o[0]; for (const c of o) c.fill(0);
    const ak = this._aktiv(f0, sr); if (!ak || !b) { if (ak && !b && ak[1] < Q) { } return; }
    this._rate._fill(this._rb, f0, sr); this._dt._fill(this._db, f0, sr);
    const bs = b.sampleRate, len = b.length, ratio0 = bs / sr;
    let ls = 0, le = len; if (this.loop) { ls = this.loopStart > 0 ? Math.min(this.loopStart * bs, len) : 0; le = this.loopEnd > 0 ? Math.min(this.loopEnd * bs, len) : len; if (le <= ls) { ls = 0; le = len; } }
    if (!this._gestartet) { this._pos = this._off * bs; this._gestartet = true; this._ende_pos = this._dur >= 0 ? this._pos + this._dur * bs : Infinity; }
    for (let i = ak[0]; i < ak[1]; i++) {
      let pos = this._pos;
      if (this.loop && pos >= le) pos = ls + (pos - ls) % (le - ls), this._pos = pos;
      if (pos >= len || pos >= this._ende_pos || (!this.loop && pos < 0)) { this._ende(); return; }
      const k = pos | 0, fr = pos - k, k1 = k + 1 < len ? k + 1 : (this.loop ? ls : k);
      for (let c = 0; c < nk; c++) { const d = b._c[c]; o[c][i] = d[k] + (d[k1] - d[k]) * fr; }
      this._pos += ratio0 * this._rb[i] * (this._db[i] ? Math.pow(2, this._db[i] / 1200) : 1);
    }
    if (ak[3] <= f0 + Q) this._ende();
  }
}
/* ---------- ConstantSource ---------- */
class ConstantSourceNode extends AudioScheduledSourceNode {
  constructor(ctx, o) { super(ctx, 0, 1); this._off = this._param('offset', 1); this._ob = new Float32Array(Q); optionen(this, o); }
  get offset() { return this._off; }
  _proc(ins, f0, sr) { const o = this._x.o[0][0]; o.fill(0); const ak = this._aktiv(f0, sr); if (!ak) return; this._off._fill(this._ob, f0, sr); for (let i = ak[0]; i < ak[1]; i++) o[i] = this._ob[i]; if (ak[3] <= f0 + Q) this._ende(); }
}
/* ---------- Biquad ---------- */
const biquadKoef = (typ, f, sr, Qv, gain) => {
  const w0 = TAU * f / sr, cw = Math.cos(w0), sw = Math.sin(w0); let b0, b1, b2, a0, a1, a2;
  const A = Math.pow(10, gain / 40);
  if (f >= sr / 2) { if (typ === 'lowpass' || typ === 'allpass') return [1, 0, 0, 0, 0]; if (typ === 'highpass' || typ === 'bandpass') return [0, 0, 0, 0, 0]; }
  if (f <= 0) { if (typ === 'lowpass' || typ === 'bandpass') return [0, 0, 0, 0, 0]; if (typ === 'highpass') return [1, 0, 0, 0, 0]; }
  const qd = Math.pow(10, Qv / 20);
  switch (typ) {
    case 'lowpass': { const al = sw / (2 * qd); b0 = (1 - cw) / 2; b1 = 1 - cw; b2 = b0; a0 = 1 + al; a1 = -2 * cw; a2 = 1 - al; break; }
    case 'highpass': { const al = sw / (2 * qd); b0 = (1 + cw) / 2; b1 = -(1 + cw); b2 = b0; a0 = 1 + al; a1 = -2 * cw; a2 = 1 - al; break; }
    case 'bandpass': { const al = sw / (2 * Math.max(Qv, 1e-4)); b0 = al; b1 = 0; b2 = -al; a0 = 1 + al; a1 = -2 * cw; a2 = 1 - al; break; }
    case 'notch': { const al = sw / (2 * Math.max(Qv, 1e-4)); b0 = 1; b1 = -2 * cw; b2 = 1; a0 = 1 + al; a1 = -2 * cw; a2 = 1 - al; break; }
    case 'allpass': { const al = sw / (2 * Math.max(Qv, 1e-4)); b0 = 1 - al; b1 = -2 * cw; b2 = 1 + al; a0 = 1 + al; a1 = -2 * cw; a2 = 1 - al; break; }
    case 'peaking': { const al = sw / (2 * Math.max(Qv, 1e-4)); b0 = 1 + al * A; b1 = -2 * cw; b2 = 1 - al * A; a0 = 1 + al / A; a1 = -2 * cw; a2 = 1 - al / A; break; }
    case 'lowshelf': { const al = sw / 2 * Math.SQRT2, s = 2 * Math.sqrt(A) * al; b0 = A * ((A + 1) - (A - 1) * cw + s); b1 = 2 * A * ((A - 1) - (A + 1) * cw); b2 = A * ((A + 1) - (A - 1) * cw - s); a0 = (A + 1) + (A - 1) * cw + s; a1 = -2 * ((A - 1) + (A + 1) * cw); a2 = (A + 1) + (A - 1) * cw - s; break; }
    case 'highshelf': { const al = sw / 2 * Math.SQRT2, s = 2 * Math.sqrt(A) * al; b0 = A * ((A + 1) + (A - 1) * cw + s); b1 = -2 * A * ((A - 1) + (A + 1) * cw); b2 = A * ((A + 1) + (A - 1) * cw - s); a0 = (A + 1) - (A - 1) * cw + s; a1 = 2 * ((A - 1) - (A + 1) * cw); a2 = (A + 1) - (A - 1) * cw - s; break; }
    default: return [1, 0, 0, 0, 0];
  }
  return [b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0];
};
class BiquadFilterNode extends AudioNode {
  constructor(ctx, o) { super(ctx, 1, 1); this._typ = 'lowpass'; this._f = this._param('frequency', 350, 0, ctx.sampleRate / 2); this._q = this._param('Q', 1, -3.4e38, 3.4e38); this._gn = this._param('gain', 0, -3.4e38, 1541); this._dt = this._param('detune', 0, -153600, 153600); this._s = []; this._fb = new Float32Array(Q); this._qb = new Float32Array(Q); this._gb = new Float32Array(Q); this._db = new Float32Array(Q); optionen(this, o); }
  get frequency() { return this._f; } get Q() { return this._q; } get gain() { return this._gn; } get detune() { return this._dt; }
  get type() { return this._typ; } set type(v) { v = S(v); if (['lowpass', 'highpass', 'bandpass', 'lowshelf', 'highshelf', 'peaking', 'notch', 'allpass'].includes(v)) this._typ = v; }
  _koef(f, sr, i) { const fr = this._fb[i] * (this._db[i] ? Math.pow(2, this._db[i] / 1200) : 1); return biquadKoef(this._typ, klampf(fr, 0, sr / 2), sr, this._qb[i], this._gb[i]); }
  _proc(ins, f0, sr) {
    const a = ins[0]; this._ausgaenge(a.length); const o = this._x.o[0];
    this._f._fill(this._fb, f0, sr); this._q._fill(this._qb, f0, sr); this._gn._fill(this._gb, f0, sr); this._dt._fill(this._db, f0, sr);
    const [b0, b1, b2, a1, a2] = this._koef(0, sr, 0);
    while (this._s.length < a.length) this._s.push([0, 0, 0, 0]);
    for (let c = 0; c < a.length; c++) {
      const s = a[c], d = o[c], st = this._s[c]; let x1 = st[0], x2 = st[1], y1 = st[2], y2 = st[3];
      for (let i = 0; i < Q; i++) { const x = s[i], y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2; x2 = x1; x1 = x; y2 = y1; y1 = y; d[i] = y; }
      if (!isFinite(y1) || !isFinite(y2)) { x1 = x2 = y1 = y2 = 0; }
      st[0] = x1; st[1] = x2; st[2] = y1; st[3] = y2;
    }
  }
  getFrequencyResponse(fr, mag, ph) {
    const sr = this._x.ctx.sampleRate; this._f._fill(this._fb, 0, sr); this._q._fill(this._qb, 0, sr); this._gn._fill(this._gb, 0, sr); this._dt._fill(this._db, 0, sr);
    const [b0, b1, b2, a1, a2] = this._koef(0, sr, 0);
    for (let k = 0; k < fr.length; k++) {
      const w = TAU * fr[k] / sr; if (!(fr[k] >= 0 && fr[k] <= sr / 2)) { mag[k] = NaN; ph[k] = NaN; continue; }
      const c1 = Math.cos(w), s1 = Math.sin(w), c2 = Math.cos(2 * w), s2 = Math.sin(2 * w);
      const nr = b0 + b1 * c1 + b2 * c2, ni = -(b1 * s1 + b2 * s2), dr = 1 + a1 * c1 + a2 * c2, di = -(a1 * s1 + a2 * s2);
      const den = dr * dr + di * di, hr = (nr * dr + ni * di) / den, hi = (ni * dr - nr * di) / den;
      mag[k] = Math.hypot(hr, hi); ph[k] = Math.atan2(hi, hr);
    }
  }
}
class IIRFilterNode extends AudioNode {
  constructor(ctx, o) { super(ctx, 1, 1); if (!o || !o.feedforward || !o.feedback) throw new TypeError('Failed to construct \'IIRFilterNode\': required member feedforward is undefined.'); const ff = Array.from(o.feedforward, Number), fb = Array.from(o.feedback, Number); if (!ff.length || ff.length > 20 || !fb.length || fb.length > 20 || fb[0] === 0 || ff.every(v => v === 0)) throw dexc('invalid IIR coefficients', 'NotSupportedError'); this._b = ff.map(v => v / fb[0]); this._a = fb.map(v => v / fb[0]); this._h = []; }
  _proc(ins) {
    const a = ins[0]; this._ausgaenge(a.length); const o = this._x.o[0], B = this._b, A = this._a, n = Math.max(B.length, A.length);
    while (this._h.length < a.length) this._h.push({ x: new Float64Array(n), y: new Float64Array(n) });
    for (let c = 0; c < a.length; c++) { const h = this._h[c]; for (let i = 0; i < Q; i++) { let y = 0; for (let k = n - 1; k > 0; k--) { h.x[k] = h.x[k - 1]; h.y[k] = h.y[k - 1]; } h.x[0] = a[c][i]; for (let k = 0; k < B.length; k++) y += B[k] * h.x[k]; for (let k = 1; k < A.length; k++) y -= A[k] * h.y[k]; h.y[0] = y; o[c][i] = y; } }
  }
  getFrequencyResponse(fr, mag, ph) { const sr = this._x.ctx.sampleRate; for (let k = 0; k < fr.length; k++) { const w = TAU * fr[k] / sr; let nr = 0, ni = 0, dr = 0, di = 0; this._b.forEach((v, j) => { nr += v * Math.cos(w * j); ni -= v * Math.sin(w * j); }); this._a.forEach((v, j) => { dr += v * Math.cos(w * j); di -= v * Math.sin(w * j); }); const den = dr * dr + di * di, hr = (nr * dr + ni * di) / den, hi = (ni * dr - nr * di) / den; mag[k] = Math.hypot(hr, hi); ph[k] = Math.atan2(hi, hr); } }
}
/* ---------- Delay ---------- */
class DelayNode extends AudioNode {
  constructor(ctx, o) { super(ctx, 1, 1); const mx = o && o.maxDelayTime !== undefined ? +o.maxDelayTime : 1; if (!(mx > 0 && mx < 180)) throw dexc('The max delay time provided (' + mx + ') is outside the range (0, 180).', 'NotSupportedError'); this._max = mx; this._dt = this._param('delayTime', 0, 0, mx); this._n = Math.ceil(mx * ctx.sampleRate) + Q + 2; this._r = []; this._w = 0; this._db = new Float32Array(Q); if (o) { const c = Object.assign({}, o); delete c.maxDelayTime; optionen(this, c); } }
  get delayTime() { return this._dt; }
  _proc(ins, f0, sr) {
    const a = ins[0]; this._ausgaenge(a.length); const o = this._x.o[0], N = this._n;
    while (this._r.length < a.length) this._r.push(new Float32Array(N));
    this._dt._fill(this._db, f0, sr);
    for (let c = 0; c < a.length; c++) { const r = this._r[c], s = a[c], d = o[c]; for (let i = 0; i < Q; i++) { const w = (this._w + i) % N; r[w] = s[i]; const dl = klampf(this._db[i] * sr, 0, this._max * sr); let p = w - dl; if (p < 0) p += N; const k = Math.floor(p), fr = p - k; d[i] = r[k % N] + (r[(k + 1) % N] - r[k % N]) * fr; } }
    this._w = (this._w + Q) % N;
  }
}
/* ---------- StereoPanner / Panner / Listener ---------- */
class StereoPannerNode extends AudioNode {
  constructor(ctx, o) { super(ctx, 1, 1); this._x.cc = 2; this._x.ccm = 'clamped-max'; this._pan = this._param('pan', 0, -1, 1); this._pb = new Float32Array(Q); optionen(this, o); }
  get pan() { return this._pan; }
  _proc(ins, f0, sr) {
    const a = ins[0]; this._ausgaenge(2); const o = this._x.o[0]; this._pan._fill(this._pb, f0, sr);
    for (let i = 0; i < Q; i++) {
      const p = klampf(this._pb[i], -1, 1); let l, r;
      if (a.length === 1) { const x = a[0][i], t = (p + 1) * Math.PI / 4; l = x * Math.cos(t); r = x * Math.sin(t); }
      else { const L = a[0][i], R = a[1][i]; if (p <= 0) { const t = (p + 1) * Math.PI / 2; l = L + R * Math.cos(t); r = R * Math.sin(t); } else { const t = p * Math.PI / 2; l = L * Math.cos(t); r = R + L * Math.sin(t); } }
      o[0][i] = l; o[1][i] = r;
    }
  }
}
class AudioListener {
  constructor(ctx) { const mk = (n, d) => new AudioParam(ctx, n, d, -3.4e38, 3.4e38); Object.defineProperty(this, '_p', { value: { positionX: mk('positionX', 0), positionY: mk('positionY', 0), positionZ: mk('positionZ', 0), forwardX: mk('forwardX', 0), forwardY: mk('forwardY', 0), forwardZ: mk('forwardZ', -1), upX: mk('upX', 0), upY: mk('upY', 1), upZ: mk('upZ', 0) } }); for (const k of Object.keys(this._p)) Object.defineProperty(this, k, { get: () => this._p[k], enumerable: true }); }
  setPosition(x, y, z) { this._p.positionX.value = x; this._p.positionY.value = y; this._p.positionZ.value = z; }
  setOrientation(x, y, z, ux, uy, uz) { const p = this._p; p.forwardX.value = x; p.forwardY.value = y; p.forwardZ.value = z; p.upX.value = ux; p.upY.value = uy; p.upZ.value = uz; }
}
class PannerNode extends AudioNode {
  constructor(ctx, o) {
    super(ctx, 1, 1); this._x.cc = 2; this._x.ccm = 'clamped-max';
    const P = (n, d) => this._param(n, d, -3.4e38, 3.4e38);
    this._px = P('positionX', 0); this._py = P('positionY', 0); this._pz = P('positionZ', 0); this._ox = P('orientationX', 1); this._oy = P('orientationY', 0); this._oz = P('orientationZ', 0);
    this.panningModel = 'equalpower'; this.distanceModel = 'inverse'; this.refDistance = 1; this.maxDistance = 10000; this.rolloffFactor = 1; this.coneInnerAngle = 360; this.coneOuterAngle = 360; this.coneOuterGain = 0;
    this._b = [0, 1, 2].map(() => new Float32Array(Q)); optionen(this, o);
  }
  get positionX() { return this._px; } get positionY() { return this._py; } get positionZ() { return this._pz; } get orientationX() { return this._ox; } get orientationY() { return this._oy; } get orientationZ() { return this._oz; }
  setPosition(x, y, z) { this._px.value = x; this._py.value = y; this._pz.value = z; } setOrientation(x, y, z) { this._ox.value = x; this._oy.value = y; this._oz.value = z; }
  _proc(ins, f0, sr) {
    const a = ins[0]; this._ausgaenge(2); const o = this._x.o[0]; const L = this._x.ctx.listener._p;
    this._px._fill(this._b[0], f0, sr); this._py._fill(this._b[1], f0, sr); this._pz._fill(this._b[2], f0, sr);
    const lx = L.positionX.value, ly = L.positionY.value, lz = L.positionZ.value, fx = L.forwardX.value, fy = L.forwardY.value, fz = L.forwardZ.value, ux = L.upX.value, uy = L.upY.value, uz = L.upZ.value;
    /* rechtes Achsenkreuz des Hoerers */
    let rx = fy * uz - fz * uy, ry = fz * ux - fx * uz, rz = fx * uy - fy * ux; const rl = Math.hypot(rx, ry, rz) || 1; rx /= rl; ry /= rl; rz /= rl;
    const dx = this._b[0][0] - lx, dy = this._b[1][0] - ly, dz = this._b[2][0] - lz, dist = Math.hypot(dx, dy, dz);
    let pan = 0; if (dist > 0) { const fl = Math.hypot(fx, fy, fz) || 1; const az = Math.atan2(dx * rx + dy * ry + dz * rz, (dx * fx + dy * fy + dz * fz) / fl); pan = Math.sin(az); }
    const rf = this.refDistance, d = klampf(dist, rf, Math.max(this.maxDistance, rf)); let g = 1;
    if (this.distanceModel === 'linear') g = 1 - this.rolloffFactor * (d - rf) / Math.max(this.maxDistance - rf, 1e-9); else if (this.distanceModel === 'exponential') g = Math.pow(d / rf, -this.rolloffFactor); else g = rf / (rf + this.rolloffFactor * (d - rf));
    g = Math.max(0, g);
    const t = (pan + 1) * Math.PI / 4, gl = Math.cos(t) * g, gr = Math.sin(t) * g;
    for (let i = 0; i < Q; i++) { const m = a.length === 1 ? a[0][i] : 0.5 * (a[0][i] + a[1][i]); o[0][i] = m * gl; o[1][i] = m * gr; }
  }
}
/* ---------- Kompressor, WaveShaper, Convolver, Analyser ---------- */
class DynamicsCompressorNode extends AudioNode {
  constructor(ctx, o) { super(ctx, 1, 1); this._x.cc = 2; this._x.ccm = 'clamped-max'; this._th = this._param('threshold', -24, -100, 0); this._kn = this._param('knee', 30, 0, 40); this._ra = this._param('ratio', 12, 1, 20); this._at = this._param('attack', 0.003, 0, 1); this._re = this._param('release', 0.25, 0, 1); this._red = 0; this._gdb = 0; optionen(this, o); }
  get threshold() { return this._th; } get knee() { return this._kn; } get ratio() { return this._ra; } get attack() { return this._at; } get release() { return this._re; } get reduction() { return this._red; }
  _proc(ins, f0, sr) {
    const a = ins[0]; this._ausgaenge(a.length); const o = this._x.o[0]; const th = this._th.value, kn = this._kn.value, ra = this._ra.value, at = Math.exp(-1 / (Math.max(this._at.value, 1e-4) * sr)), re = Math.exp(-1 / (Math.max(this._re.value, 1e-3) * sr));
    for (let i = 0; i < Q; i++) {
      let m = 0; for (let c = 0; c < a.length; c++) m = Math.max(m, Math.abs(a[c][i]));
      const lv = 20 * Math.log10(m + 1e-9); let out;
      if (2 * (lv - th) < -kn) out = lv; else if (2 * Math.abs(lv - th) <= kn) { const x = lv - th + kn / 2; out = lv + (1 / ra - 1) * x * x / (2 * kn); } else out = th + (lv - th) / ra;
      const need = out - lv, k = need < this._gdb ? at : re; this._gdb = need + (this._gdb - need) * k;
      const g = Math.pow(10, this._gdb / 20); for (let c = 0; c < a.length; c++) o[c][i] = a[c][i] * g;
    }
    this._red = this._gdb;
  }
}
class WaveShaperNode extends AudioNode {
  constructor(ctx, o) { super(ctx, 1, 1); this._c = null; this.oversample = 'none'; if (o && o.curve) { this.curve = o.curve; o = Object.assign({}, o); delete o.curve; } optionen(this, o); }
  get curve() { return this._c; } set curve(v) { if (v === null) { this._c = null; return; } if (v.length < 2) throw dexc('The curve length provided (' + v.length + ') is less than the minimum bound (2).', 'InvalidStateError'); this._c = Float32Array.from(v); }
  _proc(ins) { const a = ins[0]; this._ausgaenge(a.length); const o = this._x.o[0], c = this._c; for (let ch = 0; ch < a.length; ch++) for (let i = 0; i < Q; i++) { const x = a[ch][i]; if (!c) { o[ch][i] = x; continue; } const n = c.length, p = (n - 1) / 2 * (x + 1); if (p <= 0) o[ch][i] = c[0]; else if (p >= n - 1) o[ch][i] = c[n - 1]; else { const k = p | 0; o[ch][i] = c[k] + (c[k + 1] - c[k]) * (p - k); } } }
}
class ConvolverNode extends AudioNode {
  constructor(ctx, o) { super(ctx, 1, 1); this._b = null; this._norm = true; this._p = null; if (o && o.buffer) { this.buffer = o.buffer; o = Object.assign({}, o); delete o.buffer; } optionen(this, o); }
  get buffer() { return this._b; } set buffer(b) { if (b === null) { this._b = null; this._p = null; return; } if (!(b instanceof AudioBuffer)) throw new TypeError('Failed to set the \'buffer\' property on \'ConvolverNode\': The provided value is not of type \'AudioBuffer\'.'); if (b.sampleRate !== this._x.ctx.sampleRate) throw dexc('The buffer sample rate of ' + b.sampleRate + ' does not match the context rate of ' + this._x.ctx.sampleRate + ' Hz', 'NotSupportedError'); this._b = b; this._p = null; }
  get normalize() { return this._norm; } set normalize(v) { this._norm = !!v; this._p = null; }
  _bauen() {
    const b = this._b, len = Math.min(b.length, 2048), nch = b.numberOfChannels; let skala = 1;
    if (this._norm) { let e = 0; for (let c = 0; c < nch; c++) for (let i = 0; i < len; i++) e += b._c[c][i] * b._c[c][i]; let pw = Math.sqrt(e / (nch * len)); if (!isFinite(pw) || pw < 0.000125) pw = 0.000125; skala = 0.00125 / pw * (44100 / this._x.ctx.sampleRate); if (nch === 4) skala *= 0.5; }
    this._p = { len, nch, skala };
  }
  _proc(ins) {
    const a = ins[0]; if (!this._b) { this._ausgaenge(a.length); for (let c = 0; c < a.length; c++) this._x.o[0][c].fill(0); return; }
    if (!this._p) this._bauen();
    const { len, nch, skala } = this._p; const outCh = a.length === 1 && nch === 1 ? 1 : 2; this._ausgaenge(outCh); const o = this._x.o[0];
    if (!this._h) this._h = [new Float32Array(len + Q), new Float32Array(len + Q)];
    for (let c = 0; c < outCh; c++) {
      const h = this._h[c], ir = this._b._c[nch === 1 ? 0 : Math.min(c, nch - 1)], inp = a[Math.min(c, a.length - 1)];
      h.copyWithin(Q, 0, h.length - Q); for (let i = 0; i < Q; i++) h[Q - 1 - i] = inp[i];
      for (let i = 0; i < Q; i++) { let s = 0; const base = Q - 1 - i; for (let k = 0; k < len; k++) s += ir[k] * h[base + k]; o[c][i] = s * skala; }
    }
  }
}
class AnalyserNode extends AudioNode {
  constructor(ctx, o) { super(ctx, 1, 1); this._fft = 2048; this._tau = 0.8; this.minDecibels = -100; this.maxDecibels = -30; this._ring = new Float32Array(32768); this._w = 0; this._sm = null; if (o && o.fftSize !== undefined) { this.fftSize = o.fftSize; o = Object.assign({}, o); delete o.fftSize; } optionen(this, o); }
  get fftSize() { return this._fft; } set fftSize(v) { v = v | 0; if (v < 32 || v > 32768 || (v & (v - 1))) throw dexc('The FFT size provided (' + v + ') is not a power of two between 32 and 32768.', 'IndexSizeError'); this._fft = v; this._sm = null; }
  get frequencyBinCount() { return this._fft >> 1; }
  get smoothingTimeConstant() { return this._tau; } set smoothingTimeConstant(v) { v = +v; if (!(v >= 0 && v <= 1)) throw dexc('The provided value (' + v + ') is outside the range [0, 1].', 'IndexSizeError'); this._tau = v; }
  _proc(ins) {
    const a = ins[0]; this._ausgaenge(a.length); const o = this._x.o[0], N = this._ring.length;
    for (let c = 0; c < a.length; c++) o[c].set(a[c]);
    for (let i = 0; i < Q; i++) { let m = 0; for (let c = 0; c < a.length; c++) m += a[c][i]; this._ring[(this._w + i) % N] = m / a.length; }
    this._w = (this._w + Q) % N;
  }
  _letzte(n) { const N = this._ring.length, r = new Float32Array(n); for (let i = 0; i < n; i++) r[i] = this._ring[((this._w - n + i) % N + N) % N]; return r; }
  getFloatTimeDomainData(arr) { const t = this._letzte(this._fft); for (let i = 0; i < arr.length && i < t.length; i++) arr[i] = t[i]; }
  getByteTimeDomainData(arr) { const t = this._letzte(this._fft); for (let i = 0; i < arr.length && i < t.length; i++) arr[i] = klampf(Math.round(128 * (1 + t[i])), 0, 255); }
  _spektrum() {
    const n = this._fft, t = this._letzte(n), re = new Float64Array(n), im = new Float64Array(n);
    for (let i = 0; i < n; i++) { const w = 0.42 - 0.5 * Math.cos(TAU * i / n) + 0.08 * Math.cos(2 * TAU * i / n); re[i] = t[i] * w; }
    fft(re, im); const m = n >> 1; if (!this._sm || this._sm.length !== m) this._sm = new Float64Array(m);
    for (let k = 0; k < m; k++) { const mag = Math.hypot(re[k], im[k]) / n; this._sm[k] = this._tau * this._sm[k] + (1 - this._tau) * mag; }
    return this._sm;
  }
  getFloatFrequencyData(arr) { const s = this._spektrum(); for (let k = 0; k < arr.length && k < s.length; k++) arr[k] = 20 * Math.log10(Math.max(s[k], 1e-12)); }
  getByteFrequencyData(arr) { const s = this._spektrum(), mn = this.minDecibels, mx = this.maxDecibels; for (let k = 0; k < arr.length && k < s.length; k++) { const db = 20 * Math.log10(Math.max(s[k], 1e-12)); arr[k] = klampf(Math.round(255 * (db - mn) / (mx - mn)), 0, 255); } }
}
/* ---------- Splitter, Merger, ScriptProcessor, Media-Knoten ---------- */
class ChannelSplitterNode extends AudioNode {
  constructor(ctx, o) { const n = o && o.numberOfOutputs !== undefined ? o.numberOfOutputs | 0 : 6; if (n < 1 || n > 32) throw dexc('number of outputs (' + n + ') must be between 1 and 32.', 'IndexSizeError'); super(ctx, 1, n); this._x.ccm = 'explicit'; this._x.cc = n; this._x.ci = 'discrete'; this._ausgaenge(1); }
  _proc(ins) { const a = ins[0]; for (let k = 0; k < this._x.nOut; k++) { if (k < a.length) this._x.o[k][0].set(a[k]); else this._x.o[k][0].fill(0); } }
}
class ChannelMergerNode extends AudioNode {
  constructor(ctx, o) { const n = o && o.numberOfInputs !== undefined ? o.numberOfInputs | 0 : 6; if (n < 1 || n > 32) throw dexc('number of inputs (' + n + ') must be between 1 and 32.', 'IndexSizeError'); super(ctx, n, 1); this._x.ccm = 'explicit'; this._x.cc = 1; this._ausgaenge(n); }
  _proc(ins) { for (let k = 0; k < this._x.nIn; k++) { const a = ins[k]; const o = this._x.o[0][k]; if (a.length === 1) o.set(a[0]); else { o.fill(0); for (let i = 0; i < Q; i++) o[i] = 0.5 * (a[0][i] + (a[1] ? a[1][i] : 0)); } } }
}
class AudioProcessingEvent extends Event { constructor(t, o) { super(t, o); o = o || {}; this.playbackTime = o.playbackTime || 0; this.inputBuffer = o.inputBuffer; this.outputBuffer = o.outputBuffer; } }
nf('AudioProcessingEvent', AudioProcessingEvent);
class ScriptProcessorNode extends AudioNode {
  constructor(ctx, bs, nin, nout) {
    super(ctx, 1, 1); bs = bs | 0; if (bs === 0) bs = 4096; if (![256, 512, 1024, 2048, 4096, 8192, 16384].includes(bs)) throw dexc('buffer size (' + bs + ') must be a power of two between 256 and 16384.', 'IndexSizeError');
    this._bs = bs; this._ni = nin === undefined ? 2 : nin | 0; this._no = nout === undefined ? 2 : nout | 0; this._x.cc = this._ni; this._x.ccm = 'explicit'; this._pos = 0; this.onaudioprocess = null;
    this._in = Array.from({ length: this._ni }, () => new Float32Array(bs)); this._out = Array.from({ length: this._no }, () => new Float32Array(bs)); this._pend = null; this._ausgaenge(this._no);
  }
  get bufferSize() { return this._bs; }
  _proc(ins, f0, sr) {
    const a = ins[0], o = this._x.o[0];
    for (let c = 0; c < this._ni; c++) { const s = a[c] || a[0]; for (let i = 0; i < Q; i++) this._in[c][this._pos + i] = s[i]; }
    for (let c = 0; c < this._no; c++) for (let i = 0; i < Q; i++) o[c][i] = this._out[c][this._pos + i];
    this._pos += Q;
    if (this._pos >= this._bs) {
      this._pos = 0; const ib = new AudioBuffer({ length: this._bs, sampleRate: sr, numberOfChannels: this._ni }), ob = new AudioBuffer({ length: this._bs, sampleRate: sr, numberOfChannels: this._no });
      for (let c = 0; c < this._ni; c++) ib._c[c].set(this._in[c]);
      const ev = new AudioProcessingEvent('audioprocess', { playbackTime: (f0 + Q) / sr, inputBuffer: ib, outputBuffer: ob });
      try { this.dispatchEvent(ev); if (typeof this.onaudioprocess === 'function') this.onaudioprocess(ev); } catch (e) { report(e); }
      for (let c = 0; c < this._no; c++) this._out[c].set(ob._c[c]);
    }
  }
}
class MediaElementAudioSourceNode extends AudioNode { constructor(ctx, o) { super(ctx, 0, 1); if (!o || !o.mediaElement) throw new TypeError('Failed to construct \'MediaElementAudioSourceNode\': required member mediaElement is undefined.'); this.mediaElement = o.mediaElement; this._ausgaenge(2); } _proc() { for (const c of this._x.o[0]) c.fill(0); } }
class MediaStreamAudioSourceNode extends AudioNode { constructor(ctx, o) { super(ctx, 0, 1); if (!o || !o.mediaStream) throw new TypeError('Failed to construct \'MediaStreamAudioSourceNode\': required member mediaStream is undefined.'); this.mediaStream = o.mediaStream; this._ausgaenge(1); } _proc() { for (const c of this._x.o[0]) c.fill(0); } }
class MediaStreamAudioDestinationNode extends AudioNode { constructor(ctx) { super(ctx, 1, 0); this._x.cc = 2; this._x.ccm = 'explicit'; this.stream = typeof G.MediaStream === 'function' ? new G.MediaStream() : { getTracks() { return []; }, getAudioTracks() { return []; }, getVideoTracks() { return []; } }; } _proc() { } }
class AudioWorkletNode extends AudioNode { constructor() { throw dexc('AudioWorklet wird in diesem Browser nicht unterstuetzt.', 'InvalidStateError'); } }
class AudioWorklet { addModule() { return Promise.reject(dexc('AudioWorklet wird in diesem Browser nicht unterstuetzt.', 'NotSupportedError')); } }

/* ---------- decodeAudioData (WAV) ---------- */
const wavDecode = (ab) => {
  const u = new Uint8Array(ab), dv = new DataView(ab);
  if (u.length < 44 || String.fromCharCode(u[0], u[1], u[2], u[3]) !== 'RIFF' || String.fromCharCode(u[8], u[9], u[10], u[11]) !== 'WAVE') return null;
  let p = 12, fmt = null, data = null;
  while (p + 8 <= u.length) { const id = String.fromCharCode(u[p], u[p + 1], u[p + 2], u[p + 3]); let sz = dv.getUint32(p + 4, true); if (p + 8 + sz > u.length) sz = u.length - p - 8; if (id === 'fmt ') fmt = { tag: dv.getUint16(p + 8, true), ch: dv.getUint16(p + 10, true), sr: dv.getUint32(p + 12, true), bits: dv.getUint16(p + 22, true) }; else if (id === 'data') { data = [p + 8, sz]; } p += 8 + sz + (sz & 1); }
  if (!fmt || !data) return null;
  if (fmt.tag === 0xFFFE && u.length > 40) fmt.tag = dv.getUint16(40 - 0 + 0, true) || 1;
  if (!fmt.ch || fmt.ch > 32) return null;
  const bps = fmt.bits >> 3, n = Math.floor(data[1] / (bps * fmt.ch)); if (!n) return null;
  const out = Array.from({ length: fmt.ch }, () => new Float32Array(n));
  for (let i = 0; i < n; i++) for (let c = 0; c < fmt.ch; c++) {
    const o = data[0] + (i * fmt.ch + c) * bps; let v;
    if (fmt.tag === 3) v = fmt.bits === 32 ? dv.getFloat32(o, true) : dv.getFloat64(o, true);
    else if (fmt.bits === 8) v = (u[o] - 128) / 128; else if (fmt.bits === 16) v = dv.getInt16(o, true) / 32768; else if (fmt.bits === 24) v = ((u[o] | (u[o + 1] << 8) | (u[o + 2] << 16)) << 8 >> 8) / 8388608; else if (fmt.bits === 32) v = dv.getInt32(o, true) / 2147483648; else return null;
    out[c][i] = v;
  }
  if (fmt.tag !== 1 && fmt.tag !== 3) return null;
  return { sr: fmt.sr, ch: out };
};
const umtakten = (kan, von, nach) => {
  if (von === nach) return kan;
  const r = von / nach, n = Math.max(1, Math.round(kan[0].length / r));
  return kan.map(s => { const o = new Float32Array(n); for (let i = 0; i < n; i++) { const p = i * r, k = p | 0, f = p - k, a = s[Math.min(k, s.length - 1)], b = s[Math.min(k + 1, s.length - 1)]; o[i] = a + (b - a) * f; } return o; });
};

/* ---------- BaseAudioContext / AudioContext / OfflineAudioContext ---------- */
class BaseAudioContext extends EventTarget {
  constructor(sr, kan) {
    super();
    Object.defineProperty(this, '_lebend', { value: new Set() }); Object.defineProperty(this, '_params', { value: [] });
    this._sr = sr; this._kan = kan; this._ep = 0; this._rf = 0; this._state = 'suspended'; this.onstatechange = null;
    this._dest = new AudioDestinationNode(this, kan === 1 ? 1 : 2); this._listener = new AudioListener(this);
  }
  _spaeter(f) { spaeter(f); }
  get sampleRate() { return this._sr; } get destination() { return this._dest; } get listener() { return this._listener; } get state() { return this._state; } get audioWorklet() { return this._aw || (this._aw = new AudioWorklet()); }
  get currentTime() { return this._rf / this._sr; }
  _setState(s) { if (this._state === s) return; this._state = s; const ev = new Event('statechange'); this._spaeter(() => { try { this.dispatchEvent(ev); if (typeof this.onstatechange === 'function') this.onstatechange(ev); } catch (e) { report(e); } }); }
  _block() { this._ep++; const d = this._dest; d._run(); this._rf += Q; return d._last; }
  createGain() { return new GainNode(this); } createOscillator() { return new OscillatorNode(this); } createBufferSource() { return new AudioBufferSourceNode(this); }
  createBuffer(ch, len, sr) { return new AudioBuffer({ numberOfChannels: ch, length: len, sampleRate: sr }); }
  createBiquadFilter() { return new BiquadFilterNode(this); } createDelay(m) { return new DelayNode(this, m === undefined ? undefined : { maxDelayTime: m }); }
  createDynamicsCompressor() { return new DynamicsCompressorNode(this); } createStereoPanner() { return new StereoPannerNode(this); } createPanner() { return new PannerNode(this); }
  createWaveShaper() { return new WaveShaperNode(this); } createAnalyser() { return new AnalyserNode(this); } createConvolver() { return new ConvolverNode(this); }
  createChannelSplitter(n) { return new ChannelSplitterNode(this, { numberOfOutputs: n === undefined ? 6 : n }); } createChannelMerger(n) { return new ChannelMergerNode(this, { numberOfInputs: n === undefined ? 6 : n }); }
  createConstantSource() { return new ConstantSourceNode(this); } createIIRFilter(ff, fb) { return new IIRFilterNode(this, { feedforward: ff, feedback: fb }); }
  createPeriodicWave(re, im, o) { return new PeriodicWave(this, Object.assign({ real: re, imag: im }, o || {})); }
  createScriptProcessor(bs, i, o) { return new ScriptProcessorNode(this, bs, i, o); }
  createMediaElementSource(el) { return new MediaElementAudioSourceNode(this, { mediaElement: el }); } createMediaStreamSource(s) { return new MediaStreamAudioSourceNode(this, { mediaStream: s }); } createMediaStreamDestination() { return new MediaStreamAudioDestinationNode(this); }
  decodeAudioData(data, ok, fail) {
    const p = new Promise((res, rej) => {
      spaeter(() => {
        try {
          if (!(data instanceof ArrayBuffer)) throw new TypeError('Failed to execute \'decodeAudioData\' on \'BaseAudioContext\': parameter 1 is not of type \'ArrayBuffer\'.');
          let w = wavDecode(data);
          if (!w) {   /* Opus (Ogg/WebM), AAC (M4A/MP4/ADTS): Dekoder im Kernel (audiodec.c) */
            const r = D.dekod(data);
            if (typeof r === 'string') throw dexc('Unable to decode audio data: ' + r, 'EncodingError');
            const [sr0, kn, fr, ab] = r; w = { sr: sr0, ch: Array.from({ length: kn }, (_, c) => new Float32Array(ab, c * fr * 4, fr)) };
          }
          const k = umtakten(w.ch, w.sr, this._sr), b = new AudioBuffer({ numberOfChannels: k.length, length: k[0].length, sampleRate: this._sr }); k.forEach((c, i) => b._c[i].set(c)); res(b);
        } catch (e) { rej(e); }
      });
    });
    if (ok || fail) p.then(b => { if (ok) { try { ok(b); } catch (e) { report(e); } } }, e => { if (fail) { try { fail(e); } catch (x) { report(x); } } });
    return p;
  }
}
BaseAudioContext.prototype.createJavaScriptNode = BaseAudioContext.prototype.createScriptProcessor;
class AudioContext extends BaseAudioContext {
  constructor(o) {
    o = o || {}; const sr = o.sampleRate === undefined ? 48000 : +o.sampleRate;
    if (!(sr >= 3000 && sr <= 768000)) throw dexc('The sample rate provided (' + sr + ') is outside the range [3000, 768000].', 'NotSupportedError');
    super(sr, 2); this._hw = null; this._t = null; this._t0 = 0; this._spielt = 0; this._wartend = [];
    if (aktZeit > -1e8) this._starten(); else this._setState('suspended');
  }
  get currentTime() { return this._spielt / this._sr; }
  get baseLatency() { return 0.0107; } get outputLatency() { return 0; }
  getOutputTimestamp() { return { contextTime: this.currentTime, performanceTime: G.performance.now() }; }
  _starten() {
    if (this._state === 'closed') return;
    if (this._t === null) {
      if (this._hw === null) { const r = D.wa(0, this._sr); this._hw = r === 0; if (!this._hw && !G.__waHinweis) { G.__waHinweis = 1; try { D.msg('Web Audio: ' + (r === -1 ? 'kein Ausgabegeraet gefunden' : r === -2 ? 'Tonausgabe ist belegt' : 'Ausgabe nicht moeglich') + ' - es wird kein Ton ausgegeben, die Zeit laeuft weiter'); } catch (e) { } } }
      this._t0 = D.now() - this._rf / this._sr * 1000;
      this._t = addT(() => this._pump(), 15, [], 1);
    }
    this._setState('running');
  }
  _anhalten() { if (this._t !== null) { clr(this._t); this._t = null; } }
  _warteschlange() { if (this._hw) return D.wa(3); const gespielt = Math.floor((D.now() - this._t0) * this._sr / 1000); return this._rf - gespielt; }
  _pump() {
    if (this._state !== 'running') return;
    const t0 = D.now(), sr = this._sr; let queued = this._warteschlange();
    if (!this._hw && queued < -sr) { this._t0 = D.now() - this._rf / sr * 1000; queued = 0; }
    const ziel = Math.floor(sr * 0.08);
    while (queued < ziel && D.now() - t0 < 12) {
      const kan = this._block(); const buf = this._wbuf || (this._wbuf = new Float32Array(Q * 2));
      for (let i = 0; i < Q; i++) { buf[2 * i] = kan[0][i]; buf[2 * i + 1] = kan.length > 1 ? kan[1][i] : kan[0][i]; }
      queued += Q;
      if (this._hw) { let r = D.wa(1, Q, buf.buffer); if (r === -1) { const o = D.wa(0, sr); if (o === 0) r = D.wa(1, Q, buf.buffer); else this._hw = false; } }
    }
    const rest = Math.max(0, this._warteschlange());
    this._spielt = Math.max(this._spielt, this._rf - rest);
  }
  resume() {
    if (this._state === 'closed') return Promise.reject(dexc('Cannot resume a closed AudioContext', 'InvalidStateError'));
    if (this._state === 'running') return Promise.resolve();
    if (aktZeit > -1e8) { this._starten(); return Promise.resolve(); }
    return new Promise(res => { this._wartend.push(res); if (!this._poll) this._poll = addT(() => { if (aktZeit > -1e8) { clr(this._poll); this._poll = null; this._starten(); for (const r of this._wartend.splice(0)) r(); } }, 200, [], 1); });
  }
  suspend() { if (this._state === 'closed') return Promise.reject(dexc('Cannot suspend a closed AudioContext', 'InvalidStateError')); this._anhalten(); this._setState('suspended'); return Promise.resolve(); }
  close() { if (this._state === 'closed') return Promise.reject(dexc('Cannot close a closed AudioContext.', 'InvalidStateError')); this._anhalten(); if (this._poll) { clr(this._poll); this._poll = null; } this._setState('closed'); try { D.wa(2); } catch (e) { } return Promise.resolve(); }
  createMediaStreamDestination() { return new MediaStreamAudioDestinationNode(this); }
}
class OfflineAudioContext extends BaseAudioContext {
  constructor(a, b, c) {
    let ch, len, sr; if (a && typeof a === 'object') { ch = a.numberOfChannels === undefined ? 1 : a.numberOfChannels; len = a.length; sr = a.sampleRate; } else { ch = a; len = b; sr = c; }
    ch |= 0; len |= 0; if (ch < 1 || ch > 32) throw dexc('The number of channels provided (' + ch + ') is outside the range [1, 32].', 'NotSupportedError'); if (len < 1) throw dexc('The number of frames provided (' + len + ') is less than or equal to the minimum bound (0).', 'NotSupportedError'); sr = +sr; if (!(sr >= 3000 && sr <= 768000)) throw dexc('The sampleRate provided (' + sr + ') is outside the range [3000, 768000].', 'NotSupportedError');
    super(sr, ch); this._dest._x.cc = ch; this._len = len; this._ch = ch; this._gestartet = false; this._susp = []; this.oncomplete = null; this._setState('suspended');
  }
  get length() { return this._len; }
  suspend(t) { t = +t; if (!(t >= 0)) return Promise.reject(rangeErr('The suspend time is negative.')); if (this._gestartet && t <= this.currentTime) return Promise.reject(dexc('Suspend time is in the past.', 'InvalidStateError')); return new Promise(res => { this._susp.push({ f: Math.ceil(t * this._sr / Q) * Q, res }); this._susp.sort((x, y) => x.f - y.f); }); }
  resume() { if (this._state !== 'suspended' || !this._gestartet) return Promise.reject(dexc('Cannot resume', 'InvalidStateError')); this._weiter && this._weiter(); return Promise.resolve(); }
  startRendering() {
    if (this._gestartet) return Promise.reject(dexc('cannot call startRendering more than once', 'InvalidStateError'));
    this._gestartet = true; this._setState('running');
    const out = new AudioBuffer({ numberOfChannels: this._ch, length: this._len, sampleRate: this._sr });
    return new Promise((res, rej) => {
      const schritt = () => {
        try {
          const t0 = D.now();
          while (this._rf < this._len) {
            if (this._susp.length && this._susp[0].f <= this._rf) { const s = this._susp.shift(); this._setState('suspended'); this._weiter = () => { this._weiter = null; this._setState('running'); spaeter(schritt); }; s.res(); return; }
            const f0 = this._rf, kan = this._block(), n = Math.min(Q, this._len - f0);
            for (let c = 0; c < this._ch; c++) { const q = kan[Math.min(c, kan.length - 1)]; for (let i = 0; i < n; i++) out._c[c][f0 + i] = q[i]; }
            if (D.now() - t0 > 30) { spaeter(schritt); return; }
          }
          this._rf = this._len; this._setState('closed');
          const ev = new Event('complete'); ev.renderedBuffer = out; spaeter(() => { try { this.dispatchEvent(ev); if (typeof this.oncomplete === 'function') this.oncomplete(ev); } catch (e) { report(e); } });
          res(out);
        } catch (e) { rej(e); }
      };
      spaeter(schritt);
    });
  }
}
nf('BaseAudioContext', BaseAudioContext); nf('AudioContext', AudioContext); nf('OfflineAudioContext', OfflineAudioContext); nf('webkitAudioContext', AudioContext); nf('webkitOfflineAudioContext', OfflineAudioContext);
class OfflineAudioCompletionEvent extends Event { constructor(t, o) { super(t, o); this.renderedBuffer = o && o.renderedBuffer; } }
nf('OfflineAudioCompletionEvent', OfflineAudioCompletionEvent);
for (const [n, c] of [['AudioListener', AudioListener], ['PeriodicWave', PeriodicWave], ['GainNode', GainNode], ['OscillatorNode', OscillatorNode], ['AudioBufferSourceNode', AudioBufferSourceNode], ['ConstantSourceNode', ConstantSourceNode], ['BiquadFilterNode', BiquadFilterNode], ['IIRFilterNode', IIRFilterNode], ['DelayNode', DelayNode], ['StereoPannerNode', StereoPannerNode], ['PannerNode', PannerNode], ['DynamicsCompressorNode', DynamicsCompressorNode], ['WaveShaperNode', WaveShaperNode], ['ConvolverNode', ConvolverNode], ['AnalyserNode', AnalyserNode], ['ChannelSplitterNode', ChannelSplitterNode], ['ChannelMergerNode', ChannelMergerNode], ['ScriptProcessorNode', ScriptProcessorNode], ['MediaElementAudioSourceNode', MediaElementAudioSourceNode], ['MediaStreamAudioSourceNode', MediaStreamAudioSourceNode], ['MediaStreamAudioDestinationNode', MediaStreamAudioDestinationNode], ['AudioWorkletNode', AudioWorkletNode], ['AudioWorklet', AudioWorklet]]) nf(n, c);
/* Konstruktoren mit (ctx, options) fuer die Knoten, die oben schon so deklariert sind: die Fabriken uebergeben ctx zuerst */
/* ---------- <audio>: Dateien (Opus, AAC, WAV) ueber fetch + Dekoder + Web Audio abspielen; MediaSource-Elemente bleiben beim Player ---------- */
{
  const AE = klassenCache['HTMLAudioElement'].prototype;
  const alt = {}; for (const k of Reflect.ownKeys(AE)) alt[k] = Object.getOwnPropertyDescriptor(AE, k);
  const ZUST = new WeakMap(); let elCtx = null;
  const ms = el => { const q = D.attr(el, 'src'); return el._ms || (q && objUrls.get(q) instanceof MediaSource); };
  const zust = el => { let z = ZUST.get(el); if (!z) ZUST.set(el, z = { buf: null, laedt: null, quelle: '', node: null, gain: null, t0: 0, off: 0, spielt: false, ended: false, vol: 1, muted: false, loop: false, rate: 1, fehler: 0, takt: null, geladen: false }); return z; };
  const ctxHolen = () => { if (!elCtx || elCtx.state === 'closed') elCtx = new AudioContext(); return elCtx; };
  const quelleVon = el => { const q = D.attr(el, 'src'); if (q) return q; const l = D.suche(el, 'source[src]', 0); return l && l.length ? (D.attr(l[0], 'src') || '') : ''; };
  const pos = z => { if (!z.buf) return z.off; if (!z.spielt) return z.off; const p = z.off + (elCtx.currentTime - z.t0) * z.rate; return z.loop ? p % z.buf.duration : Math.min(p, z.buf.duration); };
  const laden = (el) => {
    const z = zust(el), q = quelleVon(el);
    if (z.laedt && z.quelle === q) return z.laedt;
    z.quelle = q; z.buf = null; z.geladen = false; z.fehler = 0; z.off = 0; z.ended = false;
    if (!q) return (z.laedt = Promise.reject(dexc('Keine Quelle', 'NotSupportedError')));
    feuer(el, 'loadstart');
    const holen = objUrls.get(q) instanceof Blob ? objUrls.get(q).arrayBuffer() : G.fetch(new URL(q, G.location.href).href).then(r => { if (!r.ok) throw dexc('HTTP ' + r.status, 'NetworkError'); return r.arrayBuffer(); });
    z.laedt = holen.then(ab => ctxHolen().decodeAudioData(ab)).then(b => {
      if (z.quelle !== q) return null;
      z.buf = b; z.geladen = true;
      for (const t of ['durationchange', 'loadedmetadata', 'loadeddata', 'canplay', 'canplaythrough']) feuer(el, t);
      return b;
    }, e => { if (z.quelle === q) { z.fehler = e && e.name === 'EncodingError' ? 4 : 2; z.msg = e && e.message || ''; feuer(el, 'error'); } throw dexc(z.msg || 'Medienfehler', z.fehler === 4 ? 'NotSupportedError' : 'NetworkError'); });
    z.laedt.catch(() => { });
    return z.laedt;
  };
  const stoppen = (z) => { if (z.node) { try { z.node.onended = null; z.node.stop(); } catch (e) { } try { z.node.disconnect(); } catch (e) { } z.node = null; } if (z.takt !== null) { clr(z.takt); z.takt = null; } };
  const starten = (el, z) => {
    const c = ctxHolen(); stoppen(z);
    const n = c.createBufferSource(); n.buffer = z.buf; n.loop = z.loop; n.playbackRate.value = z.rate;
    if (!z.gain || z.gain.context !== c) { z.gain = c.createGain(); z.gain.connect(c.destination); }
    z.gain.gain.value = z.muted ? 0 : z.vol; n.connect(z.gain);
    let off = z.off >= z.buf.duration ? 0 : z.off; z.off = off;
    n.start(0, off); z.t0 = c.currentTime; z.node = n; z.spielt = true;
    n.onended = () => { if (z.node !== n) return; z.node = null; z.spielt = false; z.off = z.buf.duration; z.ended = true; if (z.takt !== null) { clr(z.takt); z.takt = null; } feuer(el, 'timeupdate'); feuer(el, 'pause'); feuer(el, 'ended'); };
    z.takt = addT(() => feuer(el, 'timeupdate'), 250, [], 1);
  };
  const eigen = {
    play() {
      if (ms(this)) return alt.play.value.call(this);
      const z = zust(this);
      if (aktZeit < -1e8) return Promise.reject(dexc('play() failed because the user didn\'t interact with the document first.', 'NotAllowedError'));
      const el = this;
      return laden(el).then(b => {
        if (!b) throw dexc('Die Quelle wurde geaendert', 'AbortError');
        const c = ctxHolen(); const r = c.state === 'running' ? Promise.resolve() : c.resume();
        return r.then(() => { if (z.spielt) return; if (z.ended) { z.off = 0; z.ended = false; } feuer(el, 'play'); starten(el, z); spaeter(() => feuer(el, 'playing')); });
      });
    },
    pause() { if (ms(this)) return alt.pause.value.call(this); const z = zust(this); if (!z.spielt) return; z.off = pos(z); z.spielt = false; stoppen(z); feuer(this, 'timeupdate'); feuer(this, 'pause'); },
    load() { if (ms(this)) return alt.load.value.call(this); const z = zust(this); z.spielt = false; stoppen(z); z.laedt = null; z.quelle = ''; z.buf = null; if (quelleVon(this)) laden(this).catch(() => { }); },
    canPlayType(t) { t = S(t).toLowerCase(); const r = alt.canPlayType.value.call(this, t); if (r) return r; const m = /^audio\/(wav|x-wav|wave|ogg|opus|aac|mp4|x-m4a|m4a|mpeg|mp3|x-mp3|x-mpeg)(?:\s*;\s*codecs\s*=\s*"?([^"]*)"?)?/.exec(t); if (!m) return ''; const k = m[1], cod = m[2]; if (k === 'wav' || k === 'x-wav' || k === 'wave') return 'probably'; if (!cod) return /^(mpeg|mp3|x-mp3|x-mpeg)$/.test(k) ? 'probably' : 'maybe'; return cod.split(',').every(x => /^\s*(opus|mp4a\.40\.0?2|mp3|mp4a\.40\.34|mp4a\.6b|1)\s*$/.test(x)) ? 'probably' : ''; },
    get paused() { return ms(this) ? alt.paused.get.call(this) : !zust(this).spielt; },
    get ended() { return ms(this) ? alt.ended.get.call(this) : zust(this).ended; },
    get currentTime() { return ms(this) ? alt.currentTime.get.call(this) : pos(zust(this)); },
    set currentTime(v) { if (ms(this)) return alt.currentTime.set.call(this, v); v = +v; if (!(v >= 0)) return; const z = zust(this); z.ended = false; if (z.buf) v = Math.min(v, z.buf.duration); z.off = v; feuer(this, 'seeking'); if (z.spielt && z.buf) starten(this, z); spaeter(() => { feuer(this, 'timeupdate'); feuer(this, 'seeked'); }); },
    get duration() { return ms(this) ? alt.duration.get.call(this) : (zust(this).buf ? zust(this).buf.duration : NaN); },
    get readyState() { return ms(this) ? alt.readyState.get.call(this) : (zust(this).geladen ? 4 : 0); },
    get networkState() { return ms(this) ? alt.networkState.get.call(this) : (zust(this).geladen ? 1 : (quelleVon(this) ? 2 : 0)); },
    get buffered() { if (ms(this)) return alt.buffered.get.call(this); const z = zust(this); return z.buf ? bereich(0, z.buf.duration) : bereich(0, 0); },
    get seekable() { if (ms(this)) return alt.seekable.get.call(this); const z = zust(this); return z.buf ? bereich(0, z.buf.duration) : bereich(0, 0); },
    get played() { return bereich(0, 0); },
    get volume() { return ms(this) ? 1 : zust(this).vol; }, set volume(v) { if (ms(this)) return; v = +v; if (!(v >= 0 && v <= 1)) throw dexc('The volume provided (' + v + ') is outside the range [0, 1].', 'IndexSizeError'); const z = zust(this); z.vol = v; if (z.gain) z.gain.gain.value = z.muted ? 0 : v; spaeter(() => feuer(this, 'volumechange')); },
    get muted() { return ms(this) ? false : zust(this).muted; }, set muted(v) { if (ms(this)) return; const z = zust(this); z.muted = !!v; if (z.gain) z.gain.gain.value = z.muted ? 0 : z.vol; spaeter(() => feuer(this, 'volumechange')); },
    get loop() { return ms(this) ? false : zust(this).loop; }, set loop(v) { if (ms(this)) return; const z = zust(this); z.loop = !!v; if (z.node) z.node.loop = z.loop; },
    get playbackRate() { return ms(this) ? 1 : zust(this).rate; }, set playbackRate(v) { if (ms(this)) return; v = +v; if (!(v > 0)) return; const z = zust(this); if (z.spielt) { z.off = pos(z); z.t0 = elCtx.currentTime; } z.rate = v; if (z.node) z.node.playbackRate.value = v; spaeter(() => feuer(this, 'ratechange')); },
    get error() { if (ms(this)) return alt.error.get.call(this); const z = zust(this); return z.fehler ? { code: z.fehler, message: z.msg || 'Wiedergabefehler' } : null; },
    get src() { return D.attr(this, 'src') || ''; },
    set src(v) { D.attrset(this, 'src', S(v)); if (objUrls.get(S(v)) instanceof MediaSource) return alt.load.value.call(this); const z = zust(this); const lief = z.spielt; z.spielt = false; stoppen(z); z.laedt = null; z.quelle = ''; z.buf = null; z.geladen = false; if (this.autoplay || lief) this.play().catch(() => { }); else if (this.preload !== 'none') laden(this).catch(() => { }); },
  };
  const neuD = {}; for (const k of Reflect.ownKeys(eigen)) neuD[k] = Object.getOwnPropertyDescriptor(eigen, k);
  for (const k of Object.keys(neuD)) { const d = neuD[k]; d.enumerable = false; d.configurable = true; Object.defineProperty(AE, k, d); }
  /* new Audio(src) laedt sofort */
  const altAudio = G.Audio; exp('Audio', function Audio(src) { const e = altAudio(src); if (src !== undefined) laden(e).catch(() => { }); return e; });
}
}
