// SPDX-License-Identifier: MPL-2.0
// Copyright (c) 2026 Quadrat
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
/* ───────── Chromium-Abgleich Runde 7b: Speicher-Schnittstellen ─────────
   indexedDB (nur im Arbeitsspeicher, geht beim Schliessen der Seite verloren), CacheStorage, BroadcastChannel, Web Locks, Cookie Store,
   CompressionStream/DecompressionStream (deflate, deflate-raw, gzip). */
{
const dex = (m, n) => new DOMException(m, n);
const ill = () => { throw new TypeError('Illegal constructor'); };
const TOK = {};
const frei = (o, k, v) => Object.defineProperty(o, k, { value: v, writable: true, configurable: true, enumerable: true });
const aufEreignis = (t, ev) => dispatch(t, ev);
const leiste = (t) => { try { const x = new EventTarget(); for (const k of Reflect.ownKeys(x)) Object.defineProperty(t, k, Object.getOwnPropertyDescriptor(x, k)); } catch (e) { } return t; };

/* ======== Kompression ======== */
const LB = [3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258], LE = [0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0];
const DB = [1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577], DE = [0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13];
const CRC = (() => { const t = new Uint32Array(256); for (let n = 0; n < 256; n++) { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; t[n] = c >>> 0; } return t; })();
const crc32 = u => { let c = 0xffffffff; for (let i = 0; i < u.length; i++) c = CRC[(c ^ u[i]) & 255] ^ (c >>> 8); return (c ^ 0xffffffff) >>> 0; };
const adler32 = u => { let a = 1, b = 0; for (let i = 0; i < u.length; i++) { a = (a + u[i]) % 65521; b = (b + a) % 65521; } return ((b << 16) | a) >>> 0; };
function deflateRoh(u) {
  let out = new Uint8Array(Math.max(64, (u.length >> 1) + 64)), op = 0, bb = 0, bn = 0;
  const grow = n => { if (op + n > out.length) { const x = new Uint8Array((op + n) * 2); x.set(out); out = x; } };
  const bits = (v, n) => { bb |= v << bn; bn += n; while (bn >= 8) { grow(1); out[op++] = bb & 255; bb >>>= 8; bn -= 8; } };
  const huff = (code, n) => { let r = 0; for (let i = 0; i < n; i++) { r = (r << 1) | (code & 1); code >>= 1; } bits(r, n); };
  const lit = s => { if (s < 144) huff(0x30 + s, 8); else if (s < 256) huff(0x190 + s - 144, 9); else if (s < 280) huff(s - 256, 7); else huff(0xc0 + s - 280, 8); };
  bits(1, 1); bits(1, 2);
  const H = new Int32Array(1 << 15).fill(-1), prev = new Int32Array(u.length);
  const hs = i => ((u[i] << 10) ^ (u[i + 1] << 5) ^ u[i + 2]) & 32767;
  let i = 0;
  while (i < u.length) {
    let bl = 0, bd = 0;
    if (i + 2 < u.length) {
      let p = H[hs(i)], tries = 32;
      while (p >= 0 && tries-- > 0 && i - p <= 32768) { let l = 0; while (l < 258 && i + l < u.length && u[p + l] === u[i + l]) l++; if (l > bl) { bl = l; bd = i - p; if (l === 258) break; } p = prev[p]; }
    }
    const ins = j => { if (j + 2 < u.length) { const h = hs(j); prev[j] = H[h]; H[h] = j; } };
    if (bl >= 3) {
      let li = 28; while (LB[li] > bl) li--; lit(257 + li); if (LE[li]) bits(bl - LB[li], LE[li]);
      let di = 29; while (DB[di] > bd) di--; huff(di, 5); if (DE[di]) bits(bd - DB[di], DE[di]);
      for (let k = 0; k < bl; k++) ins(i + k); i += bl;
    } else { lit(u[i]); ins(i); i++; }
  }
  lit(256); if (bn) bits(0, 8 - bn);
  return out.subarray(0, op);
}
function inflateRoh(u, start) {
  let ip = start || 0, bb = 0, bn = 0, out = new Uint8Array(Math.max(256, u.length * 3)), op = 0;
  const bad = m => { throw new TypeError(m || 'Failed to read the compressed data'); };
  const need = () => { if (ip >= u.length) bad('unexpected end of compressed data'); bb |= u[ip++] << bn; bn += 8; };
  const bits = n => { while (bn < n) need(); const v = bb & ((1 << n) - 1); bb >>>= n; bn -= n; return v; };
  const grow = n => { if (op + n > out.length) { const x = new Uint8Array(Math.max(out.length * 2, op + n)); x.set(out); out = x; } };
  const build = (lens, n) => { const cnt = new Uint16Array(16), sym = new Uint16Array(n); for (let i = 0; i < n; i++) cnt[lens[i]]++; cnt[0] = 0; const off = new Uint16Array(16); for (let i = 1; i < 15; i++) off[i + 1] = off[i] + cnt[i]; for (let i = 0; i < n; i++) if (lens[i]) sym[off[lens[i]]++] = i; return { cnt, sym }; };
  const dec = h => { let code = 0, first = 0, idx = 0; for (let l = 1; l < 16; l++) { code |= bits(1); const c = h.cnt[l]; if (code - c < first) return h.sym[idx + (code - first)]; idx += c; first += c; first <<= 1; code <<= 1; } bad('invalid code'); };
  let fl = null, fd = null;
  const fest = () => { if (!fl) { const l = new Uint8Array(288); l.fill(8, 0, 144); l.fill(9, 144, 256); l.fill(7, 256, 280); l.fill(8, 280, 288); fl = build(l, 288); const d = new Uint8Array(30).fill(5); fd = build(d, 30); } };
  for (let last = 0; !last;) {
    last = bits(1); const t = bits(2);
    if (t === 0) {
      bb = 0; bn = 0; if (ip + 4 > u.length) bad(); const len = u[ip] | (u[ip + 1] << 8), nl = u[ip + 2] | (u[ip + 3] << 8); if ((len ^ 0xffff) !== nl) bad('invalid stored block'); ip += 4; if (ip + len > u.length) bad(); grow(len); out.set(u.subarray(ip, ip + len), op); op += len; ip += len;
    } else if (t === 1 || t === 2) {
      let hl, hd;
      if (t === 1) { fest(); hl = fl; hd = fd; }
      else {
        const nlen = bits(5) + 257, ndist = bits(5) + 1, ncode = bits(4) + 4; if (nlen > 286 || ndist > 30) bad();
        const ord = [16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15], lens = new Uint8Array(320);
        for (let i = 0; i < ncode; i++) lens[ord[i]] = bits(3);
        const lc = build(lens.subarray(0, 19), 19); const l2 = new Uint8Array(320);
        for (let i = 0; i < nlen + ndist;) { const s = dec(lc); if (s < 16) l2[i++] = s; else { let pv = 0, rep; if (s === 16) { if (!i) bad(); pv = l2[i - 1]; rep = 3 + bits(2); } else if (s === 17) rep = 3 + bits(3); else rep = 11 + bits(7); if (i + rep > nlen + ndist) bad(); while (rep--) l2[i++] = pv; } }
        hl = build(l2.subarray(0, nlen), nlen); hd = build(l2.subarray(nlen, nlen + ndist), ndist);
      }
      for (;;) {
        let s = dec(hl);
        if (s < 256) { grow(1); out[op++] = s; }
        else if (s === 256) break;
        else { s -= 257; if (s >= 29) bad(); const len = LB[s] + bits(LE[s]); const ds = dec(hd); if (ds >= 30) bad(); const dist = DB[ds] + bits(DE[ds]); if (dist > op) bad('invalid distance'); grow(len); for (let k = 0; k < len; k++, op++) out[op] = out[op - dist]; }
      }
    } else bad('invalid block type');
  }
  return { data: out.subarray(0, op), pos: ip - (bn >> 3) };
}
const w32 = (u, v) => { u.push(v & 255, (v >>> 8) & 255, (v >>> 16) & 255, (v >>> 24) & 255); };
function komprimieren(fmt, u) {
  const d = deflateRoh(u);
  if (fmt === 'deflate-raw') return d;
  if (fmt === 'deflate') { const o = new Uint8Array(d.length + 6); o[0] = 0x78; o[1] = 0x9c; o.set(d, 2); const a = adler32(u); o[o.length - 4] = a >>> 24; o[o.length - 3] = (a >>> 16) & 255; o[o.length - 2] = (a >>> 8) & 255; o[o.length - 1] = a & 255; return o; }
  const k = [0x1f, 0x8b, 8, 0, 0, 0, 0, 0, 0, 255], t = []; w32(t, crc32(u)); w32(t, u.length >>> 0);
  const o = new Uint8Array(k.length + d.length + 8); o.set(k); o.set(d, k.length); o.set(t, k.length + d.length); return o;
}
function entkomprimieren(fmt, u) {
  if (fmt === 'deflate-raw') return inflateRoh(u, 0).data;
  if (fmt === 'deflate') { if (u.length < 6 || (u[0] & 15) !== 8 || ((u[0] << 8) | u[1]) % 31) throw new TypeError('Failed to read the compressed data: incorrect header check'); const r = inflateRoh(u, 2); const a = adler32(r.data); if (r.pos + 4 > u.length || ((u[r.pos] << 24 | u[r.pos + 1] << 16 | u[r.pos + 2] << 8 | u[r.pos + 3]) >>> 0) !== a) throw new TypeError('Failed to read the compressed data: incorrect data check'); return r.data; }
  if (u.length < 18 || u[0] !== 0x1f || u[1] !== 0x8b || u[2] !== 8) throw new TypeError('Failed to read the compressed data: incorrect header check');
  const fl = u[3]; let p = 10; if (fl & 4) p += 2 + (u[p] | (u[p + 1] << 8)); if (fl & 8) { while (u[p++]); } if (fl & 16) { while (u[p++]); } if (fl & 2) p += 2;
  const r = inflateRoh(u, p); const c = (u[r.pos] | (u[r.pos + 1] << 8) | (u[r.pos + 2] << 16) | (u[r.pos + 3] << 24)) >>> 0; if (c !== crc32(r.data)) throw new TypeError('Failed to read the compressed data: incorrect data check'); return r.data;
}
const bytesVon = (c, wo) => { if (c instanceof ArrayBuffer) return new Uint8Array(c); if (ArrayBuffer.isView(c)) return new Uint8Array(c.buffer, c.byteOffset, c.byteLength); throw new TypeError('The provided value must be an ArrayBuffer or an ArrayBufferView'); };
const FMT = ['deflate', 'deflate-raw', 'gzip'];
const stromWandler = (fmt, f, name) => {
  if (!FMT.includes(fmt)) throw new TypeError("Failed to construct '" + name + "': Unsupported compression format: '" + fmt + "'");
  const teile = []; let n = 0;
  return new TransformStream({
    transform(c) { const u = bytesVon(c); teile.push(u.slice()); n += u.length; },
    flush(k) { const a = new Uint8Array(n); let o = 0; for (const t of teile) { a.set(t, o); o += t.length; } const r = f(fmt, a); for (let i = 0; i < r.length; i += 65536) k.enqueue(r.slice(i, i + 65536)); },
  });
};
class CompressionStream { constructor(f) { const t = stromWandler(S(f), komprimieren, 'CompressionStream'); frei(this, 'readable', t.readable); frei(this, 'writable', t.writable); } }
class DecompressionStream { constructor(f) { const t = stromWandler(S(f), entkomprimieren, 'DecompressionStream'); frei(this, 'readable', t.readable); frei(this, 'writable', t.writable); } }
exp('CompressionStream', CompressionStream); exp('DecompressionStream', DecompressionStream);

/* ======== BroadcastChannel ======== */
const BC = new Map();
class BroadcastChannel extends EventTarget {
  constructor(name) { if (arguments.length < 1) throw new TypeError("Failed to construct 'BroadcastChannel': 1 argument required, but only 0 present."); super(); hide(this, '_n', S(name)); hide(this, '_zu', false); this.onmessage = null; this.onmessageerror = null; if (!BC.has(this._n)) BC.set(this._n, new Set()); BC.get(this._n).add(this); }
  get name() { return this._n; }
  postMessage(m) {
    if (this._zu) throw dex("Failed to execute 'postMessage' on 'BroadcastChannel': Channel is closed", 'InvalidStateError');
    const kopie = structuredClone(m);
    for (const o of [...BC.get(this._n)]) if (o !== this) addT(() => { if (o._zu) return; aufEreignis(o, new MessageEvent('message', { data: structuredClone(kopie), origin: G.location ? G.location.origin : '' })); }, 0, [], 0);
  }
  close() { this._zu = true; const s = BC.get(this._n); if (s) s.delete(this); }
}
exp('BroadcastChannel', BroadcastChannel);

/* ======== Web Locks ======== */
const LK = new Map();   /* name -> { gehalten: [{mode}], warten: [] } */
class Lock { constructor() { ill(); } get name() { return this._n; } get mode() { return this._m; } }
const lockObj = (n, m) => { const l = Object.create(Lock.prototype); hide(l, '_n', n); hide(l, '_m', m); return l; };
const lkEintrag = n => { let e = LK.get(n); if (!e) LK.set(n, e = { gehalten: [], warten: [] }); return e; };
const lkFrei = (e, m) => m === 'shared' ? e.gehalten.every(h => h.m === 'shared') : e.gehalten.length === 0;
const lkPumpe = (n) => { const e = lkEintrag(n); while (e.warten.length && lkFrei(e, e.warten[0].m)) { const w = e.warten.shift(); lkStart(n, e, w); } };
const lkStart = (n, e, w) => {
  const h = { m: w.m }; e.gehalten.push(h);
  const fertig = () => { const i = e.gehalten.indexOf(h); if (i >= 0) e.gehalten.splice(i, 1); lkPumpe(n); };
  h.steal = (err) => { fertig(); h.beendet = true; };
  Promise.resolve().then(() => w.cb(lockObj(n, w.m))).then(v => { fertig(); w.ok(v); }, x => { fertig(); w.err(x); });
};
class LockManager {
  constructor() { ill(); }
  request(name, a, b) {
    let o = {}, cb = a; if (typeof a !== 'function') { o = a || {}; cb = b; }
    name = S(name); if (typeof cb !== 'function') return Promise.reject(new TypeError("Failed to execute 'request' on 'LockManager': The callback provided as parameter 2 is not a function."));
    if (name[0] === '-') return Promise.reject(dex("Failed to execute 'request' on 'LockManager': Names cannot start with '-'.", 'NotSupportedError'));
    const m = o.mode || 'exclusive'; if (m !== 'exclusive' && m !== 'shared') return Promise.reject(new TypeError("Failed to execute 'request' on 'LockManager': The provided value '" + m + "' is not a valid enum value of type LockMode."));
    if (o.steal && o.ifAvailable) return Promise.reject(dex("Failed to execute 'request' on 'LockManager': The 'steal' and 'ifAvailable' options cannot be used together.", 'NotSupportedError'));
    if (o.signal && o.signal.aborted) return Promise.reject(o.signal.reason);
    const e = lkEintrag(name);
    return new Promise((ok, err) => {
      const w = { m, cb, ok, err };
      if (o.steal) { for (const h of e.gehalten.splice(0)) { } e.warten.unshift(w); lkPumpe(name); return; }
      if (lkFrei(e, m) && !e.warten.length) { lkStart(name, e, w); return; }
      if (o.ifAvailable) { Promise.resolve().then(() => cb(null)).then(ok, err); return; }
      e.warten.push(w);
      if (o.signal) o.signal.addEventListener('abort', () => { const i = e.warten.indexOf(w); if (i >= 0) { e.warten.splice(i, 1); err(o.signal.reason); } }, { once: true });
    });
  }
  query() { const held = [], pending = []; for (const [n, e] of LK) { for (const h of e.gehalten) held.push({ name: n, mode: h.m, clientId: '' }); for (const w of e.warten) pending.push({ name: n, mode: w.m, clientId: '' }); } return Promise.resolve({ held, pending }); }
}
Object.defineProperty(G.navigator, 'locks', { value: Object.create(LockManager.prototype), configurable: true, enumerable: true, writable: true });
exp('LockManager', LockManager); exp('Lock', Lock);

/* ======== Cookie Store ======== */
class CookieChangeEvent extends Event { constructor(t, o) { super(t, o); frei(this, 'changed', (o && o.changed) || []); frei(this, 'deleted', (o && o.deleted) || []); } }
const kekse = () => { const s = D_cookie(); if (!s) return []; return s.split(/;\s*/).filter(Boolean).map(p => { const i = p.indexOf('='); return i < 0 ? { name: '', value: p } : { name: p.slice(0, i), value: p.slice(i + 1) }; }); };
const D_cookie = () => G.document.cookie;
const kObj = c => ({ name: c.name, value: c.value, domain: null, path: '/', expires: null, secure: G.location && G.location.protocol === 'https:', sameSite: 'strict' });
const kFilter = a => { if (a === undefined) return () => true; if (typeof a === 'string') return c => c.name === a; if (a && typeof a === 'object') return c => (a.name === undefined || c.name === a.name); return () => true; };
class CookieStore extends EventTarget {
  constructor() { ill(); }
  get(a) { if (arguments.length === 0) return Promise.reject(new TypeError("Failed to execute 'get' on 'CookieStore': At least one of name or url is required")); const r = kekse().filter(kFilter(a))[0]; return Promise.resolve(r ? kObj(r) : null); }
  getAll(a) { return Promise.resolve(kekse().filter(kFilter(a)).map(kObj)); }
  set(a, v) {
    let o = a; if (typeof a === 'string') o = { name: a, value: v }; if (!o || typeof o !== 'object' || o.name === undefined) return Promise.reject(new TypeError("Failed to execute 'set' on 'CookieStore': required member name is undefined."));
    const nm = S(o.name), vl = S(o.value === undefined ? '' : o.value);
    if (/[;=\r\n]/.test(nm) && !/=/.test(nm) === false) return Promise.reject(new TypeError("Failed to execute 'set' on 'CookieStore': Cookie name or value contains invalid characters"));
    let s = nm + '=' + vl + '; path=' + (o.path || '/'); if (o.expires !== undefined && o.expires !== null) s += '; expires=' + new Date(o.expires).toUTCString(); if (o.domain) s += '; domain=' + o.domain; if (o.sameSite) s += '; samesite=' + o.sameSite;
    G.document.cookie = s; this._melden([{ name: nm, value: vl }], []); return Promise.resolve();
  }
  delete(a) { const nm = S(typeof a === 'string' ? a : a && a.name); G.document.cookie = nm + '=; path=' + ((a && a.path) || '/') + '; expires=Thu, 01 Jan 1970 00:00:00 GMT'; this._melden([], [{ name: nm, value: undefined }]); return Promise.resolve(); }
  _melden(c, d) { addT(() => aufEreignis(this, new CookieChangeEvent('change', { changed: c, deleted: d })), 0, [], 0); }
}
const cs = leiste(Object.create(CookieStore.prototype)); 
exp('CookieStore', CookieStore); exp('CookieChangeEvent', CookieChangeEvent);
Object.defineProperty(G, 'cookieStore', { get() { return cs; }, configurable: true, enumerable: true });

/* ======== CacheStorage ======== */
const CS = new Map();
const anfrage = (x) => { if (x instanceof Request) return { url: x.url, methode: x.method || 'GET', req: x }; let u = S(x); try { u = new Request(u).url; } catch (e) { } return { url: u, methode: 'GET' }; };
const ohneSuche = u => u.replace(/\?[^#]*/, '');
class Cache {
  constructor() { ill(); }
  _fund(r, o) { const q = anfrage(r); o = o || {}; return this._e.filter(e => (o.ignoreSearch ? ohneSuche(e.url) === ohneSuche(q.url) : e.url === q.url) && (o.ignoreMethod || q.methode === 'GET' || q.methode === 'HEAD') ); }
  _antwort(e) { const r = new Response(e.body.slice(0), { status: e.status, statusText: e.statusText, headers: e.headers }); try { Object.defineProperty(r, 'url', { value: e.url, configurable: true }); } catch (x) { } return r; }
  match(r, o) { const f = this._fund(r, o); return Promise.resolve(f.length ? this._antwort(f[0]) : undefined); }
  matchAll(r, o) { const f = r === undefined ? this._e : this._fund(r, o); return Promise.resolve(f.map(e => this._antwort(e))); }
  async put(r, res) {
    const q = anfrage(r); if (q.methode !== 'GET') throw new TypeError("Failed to execute 'put' on 'Cache': Request method '" + q.methode + "' is unsupported");
    if (!(res instanceof Response)) throw new TypeError("Failed to execute 'put' on 'Cache': Argument 2 is not of type Response");
    if (res.status === 206) throw new TypeError("Failed to execute 'put' on 'Cache': Partial response (status code 206) is unsupported");
    if (res.bodyUsed) throw new TypeError("Failed to execute 'put' on 'Cache': Response body is already used");
    const body = await res.arrayBuffer(); const hd = []; res.headers.forEach((v, k) => hd.push([k, v]));
    const i = this._e.findIndex(e => e.url === q.url); const e = { url: q.url, status: res.status, statusText: res.statusText, headers: hd, body };
    if (i >= 0) this._e[i] = e; else this._e.push(e);
  }
  async add(r) { const q = anfrage(r); const res = await G.fetch(r); if (!res.ok) throw new TypeError("Failed to execute 'add' on 'Cache': Request failed"); await this.put(r, res); }
  async addAll(l) { const a = [...l]; const rs = await Promise.all(a.map(x => G.fetch(x))); for (const r of rs) if (!r.ok) throw new TypeError("Failed to execute 'addAll' on 'Cache': Request failed"); for (let i = 0; i < a.length; i++) await this.put(a[i], rs[i]); }
  delete(r, o) { const f = this._fund(r, o); for (const e of f) this._e.splice(this._e.indexOf(e), 1); return Promise.resolve(f.length > 0); }
  keys(r, o) { const f = r === undefined ? this._e : this._fund(r, o); return Promise.resolve(f.map(e => new Request(e.url))); }
}
class CacheStorage {
  constructor() { ill(); }
  open(n) { n = S(n); let c = CS.get(n); if (!c) { c = Object.create(Cache.prototype); hide(c, '_e', []); CS.set(n, c); } return Promise.resolve(c); }
  has(n) { return Promise.resolve(CS.has(S(n))); }
  delete(n) { return Promise.resolve(CS.delete(S(n))); }
  keys() { return Promise.resolve([...CS.keys()]); }
  async match(r, o) { for (const [n, c] of CS) { if (o && o.cacheName !== undefined && o.cacheName !== n) continue; const x = await c.match(r, o); if (x) return x; } return undefined; }
}
exp('Cache', Cache); exp('CacheStorage', CacheStorage); exp('caches', Object.create(CacheStorage.prototype));

/* ======== IndexedDB ======== */
const IDB = new Map();   /* name -> { version, stores: Map } */
const typRang = k => typeof k === 'number' ? 1 : k instanceof Date ? 2 : typeof k === 'string' ? 3 : (k instanceof ArrayBuffer || ArrayBuffer.isView(k)) ? 4 : 5;
const schluesselOk = (k, seen = []) => {
  if (typeof k === 'number') return !isNaN(k); if (typeof k === 'string') return true; if (k instanceof Date) return !isNaN(k.getTime());
  if (k instanceof ArrayBuffer || ArrayBuffer.isView(k)) return true;
  if (Array.isArray(k)) { if (seen.includes(k)) return false; seen = seen.concat([k]); for (let i = 0; i < k.length; i++) { if (!(i in k)) return false; if (!schluesselOk(k[i], seen)) return false; } return true; }
  return false;
};
const vgl = (a, b) => {
  const ra = typRang(a), rb = typRang(b); if (ra !== rb) return ra < rb ? -1 : 1;
  if (ra === 1) return a < b ? -1 : a > b ? 1 : 0; if (ra === 2) { const x = a.getTime(), y = b.getTime(); return x < y ? -1 : x > y ? 1 : 0; } if (ra === 3) return a < b ? -1 : a > b ? 1 : 0;
  if (ra === 4) { const x = bytesVon(a), y = bytesVon(b); const n = Math.min(x.length, y.length); for (let i = 0; i < n; i++) if (x[i] !== y[i]) return x[i] < y[i] ? -1 : 1; return x.length < y.length ? -1 : x.length > y.length ? 1 : 0; }
  const n = Math.min(a.length, b.length); for (let i = 0; i < n; i++) { const c = vgl(a[i], b[i]); if (c) return c; } return a.length < b.length ? -1 : a.length > b.length ? 1 : 0;
};
const keyKopie = k => Array.isArray(k) ? k.map(keyKopie) : k instanceof Date ? new Date(k.getTime()) : (k instanceof ArrayBuffer || ArrayBuffer.isView(k)) ? bytesVon(k).slice().buffer : k;
const pfadWert = (v, p) => { if (p === '') return v; let cur = v; for (const t of p.split('.')) { if (cur === null || cur === undefined) return undefined; if (typeof cur === 'string' && t === 'length') { cur = cur.length; continue; } if (!(typeof cur === 'object' || typeof cur === 'function') || !(t in Object(cur))) return undefined; cur = cur[t]; } return cur; };
const pfadGueltig = p => p === '' || p.split('.').every(t => /^[A-Za-z_$][\w$]*$/.test(t));
const keyAus = (v, kp) => { if (Array.isArray(kp)) { const r = []; for (const p of kp) { const x = pfadWert(v, p); if (x === undefined || !schluesselOk(x)) return undefined; r.push(x); } return r; } const x = pfadWert(v, kp); return x !== undefined && schluesselOk(x) ? x : undefined; };
const pfadSetzen = (v, p, k) => { const t = p.split('.'); let cur = v; for (let i = 0; i < t.length - 1; i++) { if (!(t[i] in cur) || cur[t[i]] === null || typeof cur[t[i]] !== 'object') cur[t[i]] = {}; cur = cur[t[i]]; } cur[t[t.length - 1]] = k; };

class IDBKeyRange {
  constructor() { ill(); }
  get lower() { return this._l; } get upper() { return this._u; } get lowerOpen() { return this._lo; } get upperOpen() { return this._uo; }
  includes(k) { if (arguments.length < 1) throw new TypeError("Failed to execute 'includes' on 'IDBKeyRange': 1 argument required, but only 0 present."); if (!schluesselOk(k)) throw dex("Failed to execute 'includes' on 'IDBKeyRange': The passed-in value is not a valid IndexedDB key.", 'DataError'); return bereichEnthaelt(this, k); }
  static only(v) { return mkRange(v, v, false, false, 'only'); }
  static lowerBound(v, o) { return mkRange(v, undefined, !!o, true, 'lowerBound'); }
  static upperBound(v, o) { return mkRange(undefined, v, true, !!o, 'upperBound'); }
  static bound(l, u, lo, uo) { if (vgl(l, u) > 0 || (vgl(l, u) === 0 && (lo || uo))) throw dex("Failed to execute 'bound' on 'IDBKeyRange': The lower key is greater than the upper key.", 'DataError'); return mkRange(l, u, !!lo, !!uo, 'bound'); }
}
const mkRange = (l, u, lo, uo, wo) => { for (const k of [l, u]) if (k !== undefined && !schluesselOk(k)) throw dex("Failed to execute '" + wo + "' on 'IDBKeyRange': The parameter is not a valid key.", 'DataError'); const r = Object.create(IDBKeyRange.prototype); hide(r, '_l', l === undefined ? undefined : keyKopie(l)); hide(r, '_u', u === undefined ? undefined : keyKopie(u)); hide(r, '_lo', lo); hide(r, '_uo', uo); return r; };
const bereichEnthaelt = (r, k) => { if (r._l !== undefined) { const c = vgl(k, r._l); if (c < 0 || (c === 0 && r._lo)) return false; } if (r._u !== undefined) { const c = vgl(k, r._u); if (c > 0 || (c === 0 && r._uo)) return false; } return true; };
const alsBereich = (a, wo) => { if (a === undefined || a === null) return null; if (a instanceof IDBKeyRange) return a; if (!schluesselOk(a)) throw dex("Failed to execute '" + wo + "': The parameter is not a valid key.", 'DataError'); return IDBKeyRange.only(a); };

class IDBRequest extends EventTarget {
  constructor() { ill(); }
  get result() { if (this._st !== 'done') throw dex("Failed to read the 'result' property from 'IDBRequest': The request has not finished.", 'InvalidStateError'); return this._r; }
  get error() { if (this._st !== 'done') throw dex("Failed to read the 'error' property from 'IDBRequest': The request has not finished.", 'InvalidStateError'); return this._x; }
  get readyState() { return this._st; } get source() { return this._q; } get transaction() { return this._t; }
}
class IDBOpenDBRequest extends IDBRequest { }
class IDBVersionChangeEvent extends Event { constructor(t, o) { super(t, o); frei(this, 'oldVersion', (o && o.oldVersion) || 0); frei(this, 'newVersion', o && o.newVersion !== undefined ? o.newVersion : null); } }
const mkReq = (Kl, quelle, tx) => { const r = leiste(Object.create(Kl.prototype)); hide(r, '_st', 'pending'); hide(r, '_r', undefined); hide(r, '_x', null); hide(r, '_q', quelle); hide(r, '_t', tx); return r; };

class DOMStringListX extends Array { item(i) { return this[i] === undefined ? null : this[i]; } contains(s) { return this.includes(s); } }

class IDBTransaction extends EventTarget {
  constructor() { ill(); }
  get db() { return this._db; } get mode() { return this._m; } get durability() { return 'default'; } get error() { return this._x; }
  get objectStoreNames() { const l = new DOMStringListX(); for (const n of this._ns) l.push(n); return l.sort(); }
  objectStore(n) {
    n = S(n); if (this._zu) throw dex("Failed to execute 'objectStore' on 'IDBTransaction': The transaction has finished.", 'InvalidStateError');
    if (!this._ns.includes(n) || !this._db._d.stores.has(n)) throw dex("Failed to execute 'objectStore' on 'IDBTransaction': The specified object store was not found.", 'NotFoundError');
    let o = this._os.get(n); if (!o) { o = Object.create(IDBObjectStore.prototype); hide(o, '_n', n); hide(o, '_tx', this); this._os.set(n, o); } return o;
  }
  abort() { if (this._zu) throw dex("Failed to execute 'abort' on 'IDBTransaction': The transaction has already been committed or aborted.", 'InvalidStateError'); this._abbrechen(null); }
  commit() { if (this._zu) throw dex("Failed to execute 'commit' on 'IDBTransaction': The transaction has already been committed or aborted.", 'InvalidStateError'); this._eingabe = true; }
  _abbrechen(fehler) {
    if (this._zu) return; this._zu = true; this._x = fehler;
    if (this._snap) { for (const [n, s] of this._snap) { const st = this._db._d.stores.get(n); if (st) { st.recs = s.recs; st.idx = s.idx; st.gen = s.gen; } } if (this._vorStores) { this._db._d.stores = this._vorStores; this._db._d.version = this._vorVersion; this._db._v = this._vorVersion; } }
    for (const w of this._warte.splice(0)) { w.req._st = 'done'; w.req._x = dex('The transaction was aborted, so the request cannot be fulfilled.', 'AbortError'); addT(() => aufEreignis(w.req, new Event('error', { bubbles: true, cancelable: true })), 0, [], 0); }
    addT(() => { aufEreignis(this, new Event('abort', { bubbles: true })); if (this._abbruchFolge) this._abbruchFolge(); }, 0, [], 0);
  }
  _sichern(n) { if (this._m === 'readonly') return; if (!this._snap) this._snap = new Map(); if (!this._snap.has(n)) { const s = this._db._d.stores.get(n); if (s) this._snap.set(n, { recs: s.recs.slice(), idx: new Map([...s.idx].map(([a, b]) => [a, Object.assign({}, b)])), gen: s.gen }); } }
  _anfrage(quelle, fn, Kl) {
    if (this._zu || this._fertig) throw dex('The transaction has finished.', 'TransactionInactiveError');
    const req = mkReq(Kl || IDBRequest, quelle, this); this._warte.push({ req, fn }); this._pumpe(); return req;
  }
  _pumpe() {
    if (this._laeuft) return; this._laeuft = true;
    addT(() => {
      this._laeuft = false; if (this._zu) return;
      const w = this._warte.shift();
      if (w) {
        let ok = true, res;
        try { res = w.fn(); } catch (e) { ok = false; w.req._x = e instanceof DOMException ? e : dex(S(e && e.message || e), 'UnknownError'); }
        w.req._st = 'done'; w.req._r = ok ? res : undefined;
        if (ok) { aufEreignis(w.req, new Event('success')); }
        else { const ev = new Event('error', { bubbles: true, cancelable: true }); aufEreignis(w.req, ev); if (!this._zu) { const e2 = new Event('error', { bubbles: true, cancelable: true }); const nicht = aufEreignis(this, e2); aufEreignis(this._db, new Event('error', { bubbles: true, cancelable: true })); if (ev.defaultPrevented === false && !this._zu) this._abbrechen(w.req._x); } }
        if (this._zu) return;
        if (this._warte.length) { this._pumpe(); return; }
      }
      if (!this._warte.length && !this._zu) { addT(() => { if (this._zu || this._warte.length) { if (!this._zu) this._pumpe(); return; } this._zu = true; this._fertig = true; aufEreignis(this, new Event('complete')); if (this._folge) this._folge(); }, 0, [], 0); }
    }, 0, [], 0);
  }
}
const mkTx = (db, namen, modus) => { const t = leiste(Object.create(IDBTransaction.prototype)); hide(t, '_db', db); hide(t, '_m', modus); hide(t, '_ns', namen.slice()); hide(t, '_os', new Map()); hide(t, '_warte', []); hide(t, '_x', null); hide(t, '_zu', false); hide(t, '_fertig', false); return t; };

class IDBDatabase extends EventTarget {
  constructor() { ill(); }
  get name() { return this._n; } get version() { return this._v; }
  get objectStoreNames() { const l = new DOMStringListX(); for (const n of this._d.stores.keys()) l.push(n); return l.sort(); }
  close() { this._zu = true; this._d.offen.delete(this); }
  createObjectStore(n, o) {
    const tx = this._vc; if (!tx || tx._zu) throw dex("Failed to execute 'createObjectStore' on 'IDBDatabase': The database is not running a version change transaction.", 'InvalidStateError');
    n = S(n); o = o || {}; if (this._d.stores.has(n)) throw dex("Failed to execute 'createObjectStore' on 'IDBDatabase': An object store with the specified name already exists.", 'ConstraintError');
    let kp = o.keyPath === undefined ? null : o.keyPath; if (kp !== null) { if (Array.isArray(kp)) { if (!kp.length || !kp.every(p => typeof p === 'string' && pfadGueltig(p))) throw dex("Failed to execute 'createObjectStore' on 'IDBDatabase': The keyPath option is not a valid key path.", 'SyntaxError'); } else { kp = S(kp); if (!pfadGueltig(kp)) throw dex("Failed to execute 'createObjectStore' on 'IDBDatabase': The keyPath option is not a valid key path.", 'SyntaxError'); } }
    if (o.autoIncrement && (kp === '' || Array.isArray(kp))) throw dex("Failed to execute 'createObjectStore' on 'IDBDatabase': The autoIncrement option was set but the keyPath option was empty or an array.", 'InvalidAccessError');
    this._d.stores.set(n, { kp, auto: !!o.autoIncrement, recs: [], idx: new Map(), gen: 1 }); tx._ns.push(n); return tx.objectStore(n);
  }
  deleteObjectStore(n) { const tx = this._vc; if (!tx || tx._zu) throw dex("Failed to execute 'deleteObjectStore' on 'IDBDatabase': The database is not running a version change transaction.", 'InvalidStateError'); n = S(n); if (!this._d.stores.has(n)) throw dex("Failed to execute 'deleteObjectStore' on 'IDBDatabase': The specified object store was not found.", 'NotFoundError'); this._d.stores.delete(n); const i = tx._ns.indexOf(n); if (i >= 0) tx._ns.splice(i, 1); tx._os.delete(n); }
  transaction(namen, modus) {
    if (this._zu) throw dex("Failed to execute 'transaction' on 'IDBDatabase': The database connection is closing.", 'InvalidStateError');
    if (this._vc && !this._vc._zu) throw dex("Failed to execute 'transaction' on 'IDBDatabase': A version change transaction is running.", 'InvalidStateError');
    const l = typeof namen === 'string' ? [namen] : [...namen].map(S); if (!l.length) throw dex("Failed to execute 'transaction' on 'IDBDatabase': The storeNames parameter was empty.", 'InvalidAccessError');
    for (const n of l) if (!this._d.stores.has(n)) throw dex("Failed to execute 'transaction' on 'IDBDatabase': One of the specified object stores was not found.", 'NotFoundError');
    modus = modus === undefined ? 'readonly' : modus; if (modus !== 'readonly' && modus !== 'readwrite') throw new TypeError("Failed to execute 'transaction' on 'IDBDatabase': The provided value '" + modus + "' is not a valid enum value of type IDBTransactionMode.");
    const t = mkTx(this, l, modus); t._pumpe(); return t;
  }
}

const speichern = (tx, st, n, wert, schl, neu) => {
  /* liefert den Schluessel; wirft DOMException */
  let key = schl;
  const o = st.kp;
  if (o !== null && key !== undefined) throw dex("Failed to execute '" + (neu ? 'add' : 'put') + "' on 'IDBObjectStore': The object store uses in-line keys and the key parameter was provided.", 'DataError');
  if (o === null && key === undefined && !st.auto) throw dex("Failed to execute '" + (neu ? 'add' : 'put') + "' on 'IDBObjectStore': The object store uses out-of-line keys and has no key generator and the key parameter was not provided.", 'DataError');
  let w = structuredClone(wert);
  if (o !== null) { key = keyAus(w, o); if (key === undefined) { if (!st.auto) throw dex("Failed to execute '" + (neu ? 'add' : 'put') + "' on 'IDBObjectStore': Evaluating the object store's key path did not yield a value.", 'DataError'); key = st.gen; if (typeof w !== 'object' || w === null) throw dex("Failed to execute 'put' on 'IDBObjectStore': The object store uses in-line keys and the value is not an object.", 'DataError'); pfadSetzen(w, o, key); } }
  else if (key === undefined) key = st.gen;
  if (!schluesselOk(key)) throw dex("Failed to execute '" + (neu ? 'add' : 'put') + "' on 'IDBObjectStore': The parameter is not a valid key.", 'DataError');
  key = keyKopie(key);
  return { key, w };
};
const suche = (recs, key) => { let a = 0, b = recs.length; while (a < b) { const m = (a + b) >> 1; if (vgl(recs[m][0], key) < 0) a = m + 1; else b = m; } return a; };
const indexSchluessel = (ix, w) => {
  const x = keyAus(w, ix.kp); if (x === undefined && !(Array.isArray(ix.kp))) return [];
  if (ix.multi && Array.isArray(x) === false && Array.isArray(ix.kp) === false) { const v = pfadWert(w, ix.kp); if (Array.isArray(v)) { const r = []; for (const e of v) if (schluesselOk(e) && !r.some(q => vgl(q, e) === 0)) r.push(e); return r; } }
  if (ix.multi && !Array.isArray(ix.kp)) { return x === undefined ? [] : [x]; }
  return x === undefined ? [] : [x];
};
const indexListe = (st, ix) => { const l = []; for (const [pk, v] of st.recs) for (const k of indexSchluessel(ix, v)) l.push([k, pk, v]); l.sort((a, b) => vgl(a[0], b[0]) || vgl(a[1], b[1])); return l; };
const eindeutigPruefen = (st, pk, w, ausser) => { for (const [n, ix] of st.idx) { if (!ix.unique) continue; const mein = indexSchluessel(ix, w); if (!mein.length) continue; for (const [k2, v2] of st.recs) { if (ausser !== undefined && vgl(k2, ausser) === 0) continue; for (const k of indexSchluessel(ix, v2)) for (const m of mein) if (vgl(k, m) === 0) throw dex("Unable to add key to index '" + n + "': at least one key does not satisfy the uniqueness requirements.", 'ConstraintError'); } } };

class IDBObjectStore {
  constructor() { ill(); }
  get _s() { return this._tx._db._d.stores.get(this._n); }
  get name() { return this._n; } get keyPath() { return this._s.kp; } get autoIncrement() { return this._s.auto; } get transaction() { return this._tx; }
  get indexNames() { const l = new DOMStringListX(); for (const n of this._s.idx.keys()) l.push(n); return l.sort(); }
  _schreib(wo) { if (this._tx._m === 'readonly') throw dex("Failed to execute '" + wo + "' on 'IDBObjectStore': The transaction is read-only.", 'ReadOnlyError'); if (this._tx._zu) throw dex('The transaction has finished.', 'TransactionInactiveError'); }
  _put(wo, wert, schl, neu) {
    this._schreib(wo); const st = this._s, tx = this._tx;
    if (schl !== undefined && !schluesselOk(schl)) throw dex("Failed to execute '" + wo + "' on 'IDBObjectStore': The parameter is not a valid key.", 'DataError');
    const vorab = speichern(tx, st, this._n, wert, schl === undefined ? undefined : schl, neu);
    return tx._anfrage(this, () => {
      tx._sichern(this._n); const i = suche(st.recs, vorab.key); const da = i < st.recs.length && vgl(st.recs[i][0], vorab.key) === 0;
      if (neu && da) throw dex("Unable to add key to index: A record with the given key already exists.", 'ConstraintError');
      eindeutigPruefen(st, vorab.key, vorab.w, da ? vorab.key : undefined);
      if (da) st.recs[i] = [vorab.key, vorab.w]; else st.recs.splice(i, 0, [vorab.key, vorab.w]);
      if (typeof vorab.key === 'number' && vorab.key >= st.gen) st.gen = Math.floor(vorab.key) + 1;
      return keyKopie(vorab.key);
    });
  }
  add(w, k) { return this._put('add', w, k, true); } put(w, k) { return this._put('put', w, k, false); }
  get(k) { const r = alsBereich(k, "get' on 'IDBObjectStore"); if (r === null) throw dex("Failed to execute 'get' on 'IDBObjectStore': The parameter is not a valid key.", 'DataError'); const st = this._s; return this._tx._anfrage(this, () => { for (const [key, v] of st.recs) if (bereichEnthaelt(r, key)) return structuredClone(v); return undefined; }); }
  getKey(k) { const r = alsBereich(k, "getKey' on 'IDBObjectStore"); if (r === null) throw dex("Failed to execute 'getKey' on 'IDBObjectStore': The parameter is not a valid key.", 'DataError'); const st = this._s; return this._tx._anfrage(this, () => { for (const [key] of st.recs) if (bereichEnthaelt(r, key)) return keyKopie(key); return undefined; }); }
  getAll(q, n) { const r = alsBereich(q, "getAll' on 'IDBObjectStore"), st = this._s; if (q !== null && typeof q === 'number' && n === undefined && !schluesselOk(q)) { } let lim = q !== undefined && !(q instanceof IDBKeyRange) && typeof q === 'object' && q !== null && q.count ? 0 : n; return this._tx._anfrage(this, () => { const o = []; for (const [key, v] of st.recs) { if (r && !bereichEnthaelt(r, key)) continue; o.push(structuredClone(v)); if (n && o.length >= n) break; } return o; }); }
  getAllKeys(q, n) { const r = alsBereich(q, "getAllKeys' on 'IDBObjectStore"), st = this._s; return this._tx._anfrage(this, () => { const o = []; for (const [key] of st.recs) { if (r && !bereichEnthaelt(r, key)) continue; o.push(keyKopie(key)); if (n && o.length >= n) break; } return o; }); }
  count(q) { const r = alsBereich(q, "count' on 'IDBObjectStore"), st = this._s; return this._tx._anfrage(this, () => { let c = 0; for (const [key] of st.recs) if (!r || bereichEnthaelt(r, key)) c++; return c; }); }
  delete(k) { this._schreib('delete'); const r = alsBereich(k, "delete' on 'IDBObjectStore"); if (r === null) throw dex("Failed to execute 'delete' on 'IDBObjectStore': The parameter is not a valid key.", 'DataError'); const st = this._s, tx = this._tx; return tx._anfrage(this, () => { tx._sichern(this._n); st.recs = st.recs.filter(([key]) => !bereichEnthaelt(r, key)); return undefined; }); }
  clear() { this._schreib('clear'); const st = this._s, tx = this._tx; return tx._anfrage(this, () => { tx._sichern(this._n); st.recs = []; return undefined; }); }
  openCursor(q, d) { return cursorOeffnen(this, this._s, null, alsBereich(q, "openCursor' on 'IDBObjectStore"), d, true); }
  openKeyCursor(q, d) { return cursorOeffnen(this, this._s, null, alsBereich(q, "openKeyCursor' on 'IDBObjectStore"), d, false); }
  createIndex(n, kp, o) {
    const tx = this._tx; if (!tx._db._vc || tx._db._vc !== tx) throw dex("Failed to execute 'createIndex' on 'IDBObjectStore': The database is not running a version change transaction.", 'InvalidStateError');
    n = S(n); o = o || {}; const st = this._s; if (st.idx.has(n)) throw dex("Failed to execute 'createIndex' on 'IDBObjectStore': An index with the specified name already exists.", 'ConstraintError');
    if (Array.isArray(kp) ? !kp.every(p => typeof p === 'string' && pfadGueltig(p)) || !kp.length : !pfadGueltig(S(kp))) throw dex("Failed to execute 'createIndex' on 'IDBObjectStore': The keyPath argument contains an invalid key path.", 'SyntaxError');
    if (o.multiEntry && Array.isArray(kp)) throw dex("Failed to execute 'createIndex' on 'IDBObjectStore': The keyPath argument was an array and the multiEntry option is true.", 'InvalidAccessError');
    const ix = { kp: Array.isArray(kp) ? kp.slice() : S(kp), unique: !!o.unique, multi: !!o.multiEntry };
    if (ix.unique) { const l = indexListe(st, ix); for (let i = 1; i < l.length; i++) if (vgl(l[i - 1][0], l[i][0]) === 0) throw dex("Failed to execute 'createIndex' on 'IDBObjectStore': Unable to add key to index '" + n + "': at least one key does not satisfy the uniqueness requirements.", 'ConstraintError'); }
    st.idx.set(n, ix); return this.index(n);
  }
  deleteIndex(n) { const tx = this._tx; if (!tx._db._vc || tx._db._vc !== tx) throw dex("Failed to execute 'deleteIndex' on 'IDBObjectStore': The database is not running a version change transaction.", 'InvalidStateError'); n = S(n); if (!this._s.idx.has(n)) throw dex("Failed to execute 'deleteIndex' on 'IDBObjectStore': The specified index was not found.", 'NotFoundError'); this._s.idx.delete(n); }
  index(n) { n = S(n); if (!this._s.idx.has(n)) throw dex("Failed to execute 'index' on 'IDBObjectStore': The specified index was not found.", 'NotFoundError'); const i = Object.create(IDBIndex.prototype); hide(i, '_n', n); hide(i, '_os', this); return i; }
}
class IDBIndex {
  constructor() { ill(); }
  get _ix() { return this._os._s.idx.get(this._n); }
  get name() { return this._n; } get objectStore() { return this._os; } get keyPath() { return this._ix.kp; } get unique() { return this._ix.unique; } get multiEntry() { return this._ix.multi; }
  get(k) { const r = alsBereich(k, "get' on 'IDBIndex"); if (r === null) throw dex("Failed to execute 'get' on 'IDBIndex': The parameter is not a valid key.", 'DataError'); const st = this._os._s, ix = this._ix; return this._os._tx._anfrage(this, () => { for (const [ik, , v] of indexListe(st, ix)) if (bereichEnthaelt(r, ik)) return structuredClone(v); return undefined; }); }
  getKey(k) { const r = alsBereich(k, "getKey' on 'IDBIndex"); if (r === null) throw dex("Failed to execute 'getKey' on 'IDBIndex': The parameter is not a valid key.", 'DataError'); const st = this._os._s, ix = this._ix; return this._os._tx._anfrage(this, () => { for (const [ik, pk] of indexListe(st, ix)) if (bereichEnthaelt(r, ik)) return keyKopie(pk); return undefined; }); }
  getAll(q, n) { const r = alsBereich(q, "getAll' on 'IDBIndex"), st = this._os._s, ix = this._ix; return this._os._tx._anfrage(this, () => { const o = []; for (const [ik, , v] of indexListe(st, ix)) { if (r && !bereichEnthaelt(r, ik)) continue; o.push(structuredClone(v)); if (n && o.length >= n) break; } return o; }); }
  getAllKeys(q, n) { const r = alsBereich(q, "getAllKeys' on 'IDBIndex"), st = this._os._s, ix = this._ix; return this._os._tx._anfrage(this, () => { const o = []; for (const [ik, pk] of indexListe(st, ix)) { if (r && !bereichEnthaelt(r, ik)) continue; o.push(keyKopie(pk)); if (n && o.length >= n) break; } return o; }); }
  count(q) { const r = alsBereich(q, "count' on 'IDBIndex"), st = this._os._s, ix = this._ix; return this._os._tx._anfrage(this, () => { let c = 0; for (const [ik] of indexListe(st, ix)) if (!r || bereichEnthaelt(r, ik)) c++; return c; }); }
  openCursor(q, d) { return cursorOeffnen(this, this._os._s, this._ix, alsBereich(q, "openCursor' on 'IDBIndex"), d, true); }
  openKeyCursor(q, d) { return cursorOeffnen(this, this._os._s, this._ix, alsBereich(q, "openKeyCursor' on 'IDBIndex"), d, false); }
}
class IDBCursor {
  constructor() { ill(); }
  get source() { return this._q; } get direction() { return this._d; } get key() { return this._key; } get primaryKey() { return this._pk; } get request() { return this._req; }
  _weiter(ziel) {
    if (this._fertig) throw dex("Failed to execute 'continue' on 'IDBCursor': The cursor is being iterated or has iterated past its end.", 'InvalidStateError');
    this._fertig = true; const c = this, tx = this._tx, req = this._req;
    tx._anfrage2(req, () => c._schritt(ziel));
  }
  continue(k) { if (k !== undefined && !schluesselOk(k)) throw dex("Failed to execute 'continue' on 'IDBCursor': The parameter is not a valid key.", 'DataError'); if (k !== undefined) { const c = vgl(k, this._key); const rueck = this._d === 'prev' || this._d === 'prevunique'; if (rueck ? c >= 0 : c <= 0) throw dex("Failed to execute 'continue' on 'IDBCursor': The parameter is less than or equal to this cursor's position.", 'DataError'); } this._weiter({ k }); }
  continuePrimaryKey(k, pk) { if (!this._ix) throw dex("Failed to execute 'continuePrimaryKey' on 'IDBCursor': The cursor's source is not an index.", 'InvalidAccessError'); this._weiter({ k, pk }); }
  advance(n) { if (!(n > 0)) throw new TypeError("Failed to execute 'advance' on 'IDBCursor': A count argument with value 0 (zero) was supplied, must be greater than 0."); this._weiter({ n }); }
  update(w) { if (this._tx._m === 'readonly') throw dex("Failed to execute 'update' on 'IDBCursor': The transaction is read-only.", 'ReadOnlyError'); if (this._fertig || !this._mitWert) throw dex("Failed to execute 'update' on 'IDBCursor': The cursor is being iterated or has iterated past its end.", 'InvalidStateError'); const os = this._os; if (os._s.kp !== null) { const k = keyAus(structuredClone(w), os._s.kp); if (k === undefined || vgl(k, this._pk) !== 0) throw dex("Failed to execute 'update' on 'IDBCursor': The effective key of the given value differs from the cursor's primary key.", 'DataError'); } return os._put('put', w, os._s.kp === null ? this._pk : undefined, false); }
  delete() { if (this._tx._m === 'readonly') throw dex("Failed to execute 'delete' on 'IDBCursor': The transaction is read-only.", 'ReadOnlyError'); if (this._fertig) throw dex("Failed to execute 'delete' on 'IDBCursor': The cursor is being iterated or has iterated past its end.", 'InvalidStateError'); return this._os.delete(this._pk); }
}
class IDBCursorWithValue extends IDBCursor { get value() { return this._wert; } }
IDBTransaction.prototype._anfrage2 = function (req, fn) {
  /* weitere Runde fuer eine bestehende Anfrage (Cursor): Ergebnis wieder in dieselbe Anfrage */
  if (this._zu) throw dex('The transaction has finished.', 'TransactionInactiveError');
  req._st = 'pending'; this._warte.push({ req, fn }); this._pumpe();
};
const cursorOeffnen = (quelle, st, ix, bereich, richtung, mitWert) => {
  richtung = richtung || 'next'; if (!['next', 'nextunique', 'prev', 'prevunique'].includes(richtung)) throw new TypeError("Failed to execute 'openCursor': The provided value '" + richtung + "' is not a valid enum value of type IDBCursorDirection.");
  const os = ix ? quelle._os : quelle, tx = os._tx;
  const rueck = richtung[0] === 'p', einzig = richtung.endsWith('unique');
  const c = Object.create((mitWert ? IDBCursorWithValue : IDBCursor).prototype);
  hide(c, '_q', quelle); hide(c, '_os', os); hide(c, '_tx', tx); hide(c, '_d', richtung); hide(c, '_ix', ix); hide(c, '_mitWert', mitWert); hide(c, '_fertig', false); hide(c, '_key', undefined); hide(c, '_pk', undefined); hide(c, '_wert', undefined);
  let liste = null, pos = -1;
  c._schritt = (ziel) => {
    if (!liste) {
      liste = ix ? indexListe(st, ix).map(e => [e[0], e[1]]) : st.recs.map(e => [e[0], e[0]]);
      liste = liste.filter(e => !bereich || bereichEnthaelt(bereich, e[0])); if (rueck) liste.reverse();
    }
    let n = 1; let kz, pkz; if (ziel) { if (ziel.n) n = ziel.n; kz = ziel.k; pkz = ziel.pk; }
    let alt = pos >= 0 ? liste[pos] : null;
    for (;;) {
      pos++;
      if (pos >= liste.length) { c._fertig = true; return null; }
      const e = liste[pos];
      if (einzig && alt && vgl(alt[0], e[0]) === 0) continue;
      if (kz !== undefined) { const cmp = vgl(e[0], kz); if (rueck ? cmp > 0 : cmp < 0) continue; if (pkz !== undefined && cmp === 0) { const pc = vgl(e[1], pkz); if (rueck ? pc > 0 : pc < 0) continue; } }
      if (--n > 0) continue;
      const rec = st.recs[suche(st.recs, e[1])]; if (!rec || vgl(rec[0], e[1]) !== 0) continue;
      c._key = keyKopie(e[0]); c._pk = keyKopie(e[1]); if (mitWert) c._wert = structuredClone(rec[1]); c._fertig = false; return c;
    }
  };
  const req = tx._anfrage(quelle, () => c._schritt(null)); hide(c, '_req', req);
  return req;
};

class IDBFactory {
  constructor() { ill(); }
  open(name, ver) {
    if (arguments.length < 1) throw new TypeError("Failed to execute 'open' on 'IDBFactory': 1 argument required, but only 0 present.");
    name = S(name); if (ver !== undefined) { ver = Math.floor(+ver); if (!(ver >= 1) || ver > 9007199254740991) throw new TypeError("Failed to execute 'open' on 'IDBFactory': The version provided must be a positive integer."); }
    const req = mkReq(IDBOpenDBRequest, null, null);
    addT(() => { try {
      let d = IDB.get(name); const alt = d ? d.version : 0; const neu = ver === undefined ? (alt || 1) : ver;
      if (neu < alt) { req._st = 'done'; req._x = dex("The requested version (" + neu + ") is less than the existing version (" + alt + ").", 'VersionError'); aufEreignis(req, new Event('error', { bubbles: true, cancelable: true })); return; }
      if (!d) { d = { version: 0, stores: new Map(), offen: new Set() }; IDB.set(name, d); }
      const db = leiste(Object.create(IDBDatabase.prototype)); hide(db, '_n', name); hide(db, '_d', d); hide(db, '_v', d.version); hide(db, '_zu', false); hide(db, '_vc', null);
      const fertig = () => { if (db._zu) { req._st = 'done'; req._x = dex('The connection was closed.', 'AbortError'); aufEreignis(req, new Event('error', { bubbles: true, cancelable: true })); return; } d.offen.add(db); req._st = 'done'; req._r = db; aufEreignis(req, new Event('success')); };
      if (neu > d.version) {
        /* andere Verbindungen zum Schliessen auffordern */
        for (const o of [...d.offen]) { if (!o._zu) aufEreignis(o, new IDBVersionChangeEvent('versionchange', { oldVersion: d.version, newVersion: neu })); }
        if ([...d.offen].some(o => !o._zu)) { aufEreignis(req, new IDBVersionChangeEvent('blocked', { oldVersion: d.version, newVersion: neu })); }
        const vor = d.version; const tx = mkTx(db, [...d.stores.keys()], 'versionchange'); db._vc = tx;
        tx._vorStores = new Map([...d.stores].map(([n, s]) => [n, { kp: s.kp, auto: s.auto, recs: s.recs.slice(), idx: new Map([...s.idx].map(([a, b]) => [a, Object.assign({}, b)])), gen: s.gen }])); tx._vorVersion = vor;
        d.version = neu; db._v = neu; req._t = tx; req._st = 'done'; req._r = db;
        tx._folge = () => { db._vc = null; req._t = null; fertig(); };
        tx._abbruchFolge = () => { db._vc = null; db._zu = true; if (vor === 0) IDB.delete(name); req._st = 'done'; req._r = undefined; req._x = dex('The upgrade transaction was aborted.', 'AbortError'); aufEreignis(req, new Event('error', { bubbles: true, cancelable: true })); };
        aufEreignis(req, new IDBVersionChangeEvent('upgradeneeded', { oldVersion: vor, newVersion: neu }));
        tx._pumpe();
      } else fertig();
    } catch (e) { D.msg('indexedDB.open: ' + (e && e.stack || e)); } }, 0, [], 0);
    return req;
  }
  deleteDatabase(name) {
    name = S(name); const req = mkReq(IDBOpenDBRequest, null, null);
    addT(() => { const d = IDB.get(name); const v = d ? d.version : 0; if (d) { for (const o of [...d.offen]) if (!o._zu) aufEreignis(o, new IDBVersionChangeEvent('versionchange', { oldVersion: v, newVersion: null })); for (const o of d.offen) o._zu = true; IDB.delete(name); } req._st = 'done'; req._r = undefined; aufEreignis(req, new IDBVersionChangeEvent('success', { oldVersion: v, newVersion: null })); }, 0, [], 0);
    return req;
  }
  databases() { return Promise.resolve([...IDB].filter(([, d]) => d.version > 0).map(([name, d]) => ({ name, version: d.version }))); }
  cmp(a, b) { if (arguments.length < 2) throw new TypeError("Failed to execute 'cmp' on 'IDBFactory': 2 arguments required, but only " + arguments.length + " present."); if (!schluesselOk(a) || !schluesselOk(b)) throw dex("Failed to execute 'cmp' on 'IDBFactory': The parameter is not a valid key.", 'DataError'); return vgl(a, b); }
}
for (const [k, v] of Object.entries({ IDBFactory, IDBDatabase, IDBTransaction, IDBObjectStore, IDBIndex, IDBCursor, IDBCursorWithValue, IDBKeyRange, IDBRequest, IDBOpenDBRequest, IDBVersionChangeEvent })) exp(k, v);
Object.defineProperty(G, 'indexedDB', { value: Object.create(IDBFactory.prototype), configurable: true, enumerable: true, writable: true });
}
