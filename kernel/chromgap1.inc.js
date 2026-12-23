// SPDX-License-Identifier: MPL-2.0
// Copyright (c) 2026 Quadrat
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
/* ───────── Chromium-Gegenstuecke, Etappe 1: Geometrie, fehlende Klassen, crypto.subtle (Digest/HMAC), matchMedia ───────── */
{
const neu = (n, c) => { if (!(n in G)) exp(n, c); return G[n]; };
const num = (v, d = 0) => { v = +v; return v === v ? v : d; };
/* --- DOMPoint / DOMRect / DOMQuad / DOMMatrix --- */
class DOMPointReadOnly {
  constructor(x = 0, y = 0, z = 0, w = 1) { this._x = num(x); this._y = num(y); this._z = num(z); this._w = num(w, 1); }
  get x() { return this._x; } get y() { return this._y; } get z() { return this._z; } get w() { return this._w; }
  static fromPoint(p = {}) { return new this(p.x, p.y, p.z, p.w === undefined ? 1 : p.w); }
  matrixTransform(m) { return DOMPoint.fromPoint(DOMMatrixReadOnly.fromMatrix(m)._punkt(this)); }
  toJSON() { return { x: this._x, y: this._y, z: this._z, w: this._w }; }
}
class DOMPoint extends DOMPointReadOnly {
  get x() { return this._x; } set x(v) { this._x = num(v); } get y() { return this._y; } set y(v) { this._y = num(v); }
  get z() { return this._z; } set z(v) { this._z = num(v); } get w() { return this._w; } set w(v) { this._w = num(v, 1); }
}
class DOMRectReadOnly {
  constructor(x = 0, y = 0, w = 0, h = 0) { this._x = num(x); this._y = num(y); this._w = num(w); this._h = num(h); }
  get x() { return this._x; } get y() { return this._y; } get width() { return this._w; } get height() { return this._h; }
  get top() { return Math.min(this._y, this._y + this._h); } get bottom() { return Math.max(this._y, this._y + this._h); }
  get left() { return Math.min(this._x, this._x + this._w); } get right() { return Math.max(this._x, this._x + this._w); }
  static fromRect(r = {}) { return new this(r.x, r.y, r.width, r.height); }
  toJSON() { return { x: this.x, y: this.y, width: this.width, height: this.height, top: this.top, right: this.right, bottom: this.bottom, left: this.left }; }
}
class DOMRect extends DOMRectReadOnly {
  get x() { return this._x; } set x(v) { this._x = num(v); } get y() { return this._y; } set y(v) { this._y = num(v); }
  get width() { return this._w; } set width(v) { this._w = num(v); } get height() { return this._h; } set height(v) { this._h = num(v); }
}
class DOMRectList { constructor() { this.length = 0; } item(i) { return this[i] || null; } *[Symbol.iterator]() { for (let i = 0; i < this.length; i++) yield this[i]; } }
class DOMQuad {
  constructor(a, b, c, d) { this.p1 = DOMPoint.fromPoint(a); this.p2 = DOMPoint.fromPoint(b); this.p3 = DOMPoint.fromPoint(c); this.p4 = DOMPoint.fromPoint(d); }
  static fromRect(r = {}) { const x = num(r.x), y = num(r.y), w = num(r.width), h = num(r.height); return new DOMQuad({ x, y }, { x: x + w, y }, { x: x + w, y: y + h }, { x, y: y + h }); }
  static fromQuad(q = {}) { return new DOMQuad(q.p1, q.p2, q.p3, q.p4); }
  getBounds() { const xs = [this.p1.x, this.p2.x, this.p3.x, this.p4.x], ys = [this.p1.y, this.p2.y, this.p3.y, this.p4.y]; const x = Math.min(...xs), y = Math.min(...ys); return new DOMRect(x, y, Math.max(...xs) - x, Math.max(...ys) - y); }
  toJSON() { return { p1: this.p1.toJSON(), p2: this.p2.toJSON(), p3: this.p3.toJSON(), p4: this.p4.toJSON() }; }
}
/* Matrix: spaltenweise 16 Werte m11..m44 (wie CSS matrix3d) */
const ID16 = () => [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1];
const mmul = (a, b) => { const r = new Array(16).fill(0); for (let c = 0; c < 4; c++) for (let rr = 0; rr < 4; rr++) { let s = 0; for (let k = 0; k < 4; k++) s += a[k * 4 + rr] * b[c * 4 + k]; r[c * 4 + rr] = s; } return r; };
const minv = m => {
  const a = m.slice(), r = ID16(); const at = (M, c, rr) => M[c * 4 + rr];
  for (let c = 0; c < 4; c++) {
    let p = c; for (let i = c + 1; i < 4; i++) if (Math.abs(at(a, c, i)) > Math.abs(at(a, c, p))) p = i;
    if (Math.abs(at(a, c, p)) < 1e-12) return null;
    if (p !== c) for (let k = 0; k < 4; k++) { let t = a[k * 4 + c]; a[k * 4 + c] = a[k * 4 + p]; a[k * 4 + p] = t; t = r[k * 4 + c]; r[k * 4 + c] = r[k * 4 + p]; r[k * 4 + p] = t; }
    const d = at(a, c, c); for (let k = 0; k < 4; k++) { a[k * 4 + c] /= d; r[k * 4 + c] /= d; }
    for (let i = 0; i < 4; i++) if (i !== c) { const f = at(a, c, i); if (f) for (let k = 0; k < 4; k++) { a[k * 4 + i] -= f * a[k * 4 + c]; r[k * 4 + i] -= f * r[k * 4 + c]; } }
  }
  return r;
};
const MN = ['m11', 'm12', 'm13', 'm14', 'm21', 'm22', 'm23', 'm24', 'm31', 'm32', 'm33', 'm34', 'm41', 'm42', 'm43', 'm44'];
const rad = d => d * Math.PI / 180;
const mparse = s => {
  s = S(s).trim(); if (!s || s === 'none') return ID16();
  let m = ID16(); const re = /([a-zA-Z0-9]+)\(([^)]*)\)/g; let t;
  while ((t = re.exec(s))) {
    const f = t[1].toLowerCase(), v = t[2].split(',').map(x => parseFloat(x));
    let q = ID16();
    if (f === 'matrix' && v.length === 6) q = [v[0], v[1], 0, 0, v[2], v[3], 0, 0, 0, 0, 1, 0, v[4], v[5], 0, 1];
    else if (f === 'matrix3d' && v.length === 16) q = v;
    else if (f === 'translate' || f === 'translatex' || f === 'translatey' || f === 'translate3d' || f === 'translatez') { const tx = f === 'translatey' || f === 'translatez' ? 0 : v[0], ty = f === 'translatey' ? v[0] : (f === 'translatex' || f === 'translatez' ? 0 : (v[1] || 0)), tz = f === 'translatez' ? v[0] : (f === 'translate3d' ? (v[2] || 0) : 0); q[12] = tx || 0; q[13] = ty || 0; q[14] = tz; }
    else if (f === 'scale' || f === 'scalex' || f === 'scaley' || f === 'scale3d' || f === 'scalez') { q[0] = f === 'scaley' || f === 'scalez' ? 1 : v[0]; q[5] = f === 'scalex' || f === 'scalez' ? 1 : (f === 'scaley' ? v[0] : (v.length > 1 ? v[1] : v[0])); q[10] = f === 'scalez' ? v[0] : (f === 'scale3d' ? v[2] : 1); }
    else if (f === 'rotate' || f === 'rotatez') { const a = rad(v[0]), c = Math.cos(a), sn = Math.sin(a); q[0] = c; q[1] = sn; q[4] = -sn; q[5] = c; }
    else if (f === 'rotatex') { const a = rad(v[0]), c = Math.cos(a), sn = Math.sin(a); q[5] = c; q[6] = sn; q[9] = -sn; q[10] = c; }
    else if (f === 'rotatey') { const a = rad(v[0]), c = Math.cos(a), sn = Math.sin(a); q[0] = c; q[2] = -sn; q[8] = sn; q[10] = c; }
    else if (f === 'skewx') q[4] = Math.tan(rad(v[0]));
    else if (f === 'skewy') q[1] = Math.tan(rad(v[0]));
    else if (f === 'skew') { q[4] = Math.tan(rad(v[0])); q[1] = Math.tan(rad(v[1] || 0)); }
    else if (f === 'perspective') q[11] = v[0] ? -1 / v[0] : 0;
    else throw new SyntaxError('Failed to construct \'DOMMatrix\': Invalid transform ' + t[0]);
    m = mmul(m, q);
  }
  return m;
};
class DOMMatrixReadOnly {
  constructor(init) {
    let v = ID16();
    if (typeof init === 'string') v = mparse(init);
    else if (init && typeof init.length === 'number') { if (init.length === 6) v = [init[0], init[1], 0, 0, init[2], init[3], 0, 0, 0, 0, 1, 0, init[4], init[5], 0, 1]; else if (init.length === 16) v = Array.from(init, Number); else throw new TypeError('Failed to construct \'DOMMatrix\': The sequence must contain 6 elements for a 2D matrix or 16 elements for a 3D matrix.'); }
    this._v = v;
  }
  get is2D() { const v = this._v; return !(v[2] || v[3] || v[6] || v[7] || v[8] || v[9] || v[11] || v[14]) && v[10] === 1 && v[15] === 1; }
  get isIdentity() { const v = this._v, i = ID16(); return v.every((x, k) => x === i[k]); }
  get a() { return this._v[0]; } get b() { return this._v[1]; } get c() { return this._v[4]; } get d() { return this._v[5]; } get e() { return this._v[12]; } get f() { return this._v[13]; }
  _neu(v) { const m = new this.constructor(); m._v = v; return m; }
  static fromMatrix(o = {}) { if (o instanceof DOMMatrixReadOnly) return new this(o._v); const v = ID16(); if ('a' in o || 'b' in o || 'c' in o || 'd' in o || 'e' in o || 'f' in o) { v[0] = num(o.a, 1); v[1] = num(o.b); v[4] = num(o.c); v[5] = num(o.d, 1); v[12] = num(o.e); v[13] = num(o.f); } MN.forEach((k, i) => { if (k in o) v[i] = num(o[k], v[i]); }); return new this(v); }
  static fromFloat32Array(a) { return new this(a); } static fromFloat64Array(a) { return new this(a); }
  multiply(o) { return this._neu(mmul(this._v, DOMMatrixReadOnly.fromMatrix(o)._v)); }
  translate(x = 0, y = 0, z = 0) { const q = ID16(); q[12] = num(x); q[13] = num(y); q[14] = num(z); return this._neu(mmul(this._v, q)); }
  scale(sx = 1, sy, sz = 1, ox = 0, oy = 0, oz = 0) { if (sy === undefined) sy = sx; const q = ID16(); q[0] = num(sx, 1); q[5] = num(sy, 1); q[10] = num(sz, 1); return this.translate(ox, oy, oz)._neu(mmul(this.translate(ox, oy, oz)._v, q)).translate(-ox, -oy, -oz); }
  scale3d(s = 1, ox = 0, oy = 0, oz = 0) { return this.scale(s, s, s, ox, oy, oz); }
  scaleNonUniform(sx = 1, sy = 1) { return this.scale(sx, sy, 1); }
  rotate(rx = 0, ry, rz) { if (ry === undefined && rz === undefined) { rz = rx; rx = 0; ry = 0; } ry = num(ry); rz = num(rz); let m = this._v; const R = (a, i, j, k) => { const c = Math.cos(rad(a)), s = Math.sin(rad(a)), q = ID16(); q[i] = c; q[j] = s; q[k] = -s; q[i === 0 ? 0 : i] = c; return q; }; const qz = ID16(), a1 = rad(rz); qz[0] = Math.cos(a1); qz[1] = Math.sin(a1); qz[4] = -Math.sin(a1); qz[5] = Math.cos(a1); const qy = ID16(), a2 = rad(ry); qy[0] = Math.cos(a2); qy[2] = -Math.sin(a2); qy[8] = Math.sin(a2); qy[10] = Math.cos(a2); const qx = ID16(), a3 = rad(num(rx)); qx[5] = Math.cos(a3); qx[6] = Math.sin(a3); qx[9] = -Math.sin(a3); qx[10] = Math.cos(a3); return this._neu(mmul(mmul(mmul(m, qz), qy), qx)); }
  rotateFromVector(x = 0, y = 0) { return this.rotate(x === 0 && y === 0 ? 0 : Math.atan2(y, x) * 180 / Math.PI); }
  rotateAxisAngle(x = 0, y = 0, z = 1, ang = 0) { const l = Math.hypot(x, y, z) || 1; x /= l; y /= l; z /= l; const a = rad(ang), c = Math.cos(a), s = Math.sin(a), t = 1 - c; const q = [t * x * x + c, t * x * y + z * s, t * x * z - y * s, 0, t * x * y - z * s, t * y * y + c, t * y * z + x * s, 0, t * x * z + y * s, t * y * z - x * s, t * z * z + c, 0, 0, 0, 0, 1]; return this._neu(mmul(this._v, q)); }
  skewX(a = 0) { const q = ID16(); q[4] = Math.tan(rad(num(a))); return this._neu(mmul(this._v, q)); }
  skewY(a = 0) { const q = ID16(); q[1] = Math.tan(rad(num(a))); return this._neu(mmul(this._v, q)); }
  flipX() { return this._neu(mmul(this._v, [-1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1])); }
  flipY() { return this._neu(mmul(this._v, [1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1])); }
  inverse() { const r = minv(this._v); return this._neu(r || new Array(16).fill(NaN)); }
  _punkt(p) { const v = this._v, x = p.x || 0, y = p.y || 0, z = p.z || 0, w = p.w === undefined ? 1 : p.w; return { x: v[0] * x + v[4] * y + v[8] * z + v[12] * w, y: v[1] * x + v[5] * y + v[9] * z + v[13] * w, z: v[2] * x + v[6] * y + v[10] * z + v[14] * w, w: v[3] * x + v[7] * y + v[11] * z + v[15] * w }; }
  transformPoint(p = {}) { return DOMPoint.fromPoint(this._punkt(p)); }
  toFloat32Array() { return new Float32Array(this._v); } toFloat64Array() { return new Float64Array(this._v); }
  toJSON() { const o = { a: this.a, b: this.b, c: this.c, d: this.d, e: this.e, f: this.f }; MN.forEach((k, i) => { o[k] = this._v[i]; }); o.is2D = this.is2D; o.isIdentity = this.isIdentity; return o; }
  toString() { const f = x => (Object.is(x, -0) ? 0 : x); if (!this._v.every(Number.isFinite)) throw new DOMException('Failed to execute \'toString\' on \'DOMMatrix\': cannot serialize a non-finite matrix.', 'InvalidStateError'); return this.is2D ? 'matrix(' + [0, 1, 4, 5, 12, 13].map(i => f(this._v[i])).join(', ') + ')' : 'matrix3d(' + this._v.map(f).join(', ') + ')'; }
}
class DOMMatrix extends DOMMatrixReadOnly {
  multiplySelf(o) { this._v = mmul(this._v, DOMMatrixReadOnly.fromMatrix(o)._v); return this; } preMultiplySelf(o) { this._v = mmul(DOMMatrixReadOnly.fromMatrix(o)._v, this._v); return this; }
  translateSelf(...a) { this._v = this.translate(...a)._v; return this; } scaleSelf(...a) { this._v = this.scale(...a)._v; return this; } scale3dSelf(...a) { this._v = this.scale3d(...a)._v; return this; }
  rotateSelf(...a) { this._v = this.rotate(...a)._v; return this; } rotateFromVectorSelf(...a) { this._v = this.rotateFromVector(...a)._v; return this; } rotateAxisAngleSelf(...a) { this._v = this.rotateAxisAngle(...a)._v; return this; }
  skewXSelf(a) { this._v = this.skewX(a)._v; return this; } skewYSelf(a) { this._v = this.skewY(a)._v; return this; } invertSelf() { this._v = this.inverse()._v; return this; }
  setMatrixValue(s) { this._v = mparse(s); return this; }
}
{ const ach = { a: 0, b: 1, c: 4, d: 5, e: 12, f: 13 };
  for (const k of Object.keys(ach)) for (const P of [DOMMatrix.prototype]) Object.defineProperty(P, k, { get() { return this._v[ach[k]]; }, set(x) { this._v[ach[k]] = num(x); }, configurable: true });
  MN.forEach((k, i) => { Object.defineProperty(DOMMatrixReadOnly.prototype, k, { get() { return this._v[i]; }, configurable: true }); Object.defineProperty(DOMMatrix.prototype, k, { get() { return this._v[i]; }, set(x) { this._v[i] = num(x); }, configurable: true }); }); }
for (const [n, c] of [['DOMPointReadOnly', DOMPointReadOnly], ['DOMPoint', DOMPoint], ['DOMRectReadOnly', DOMRectReadOnly], ['DOMRect', DOMRect], ['DOMRectList', DOMRectList], ['DOMQuad', DOMQuad], ['DOMMatrixReadOnly', DOMMatrixReadOnly], ['DOMMatrix', DOMMatrix]]) neu(n, c);
if (!G.WebKitCSSMatrix) exp('WebKitCSSMatrix', DOMMatrix);
if (!G.SVGMatrix) exp('SVGMatrix', DOMMatrix);
/* getBoundingClientRect / getClientRects liefern DOMRect */
{
  const alt = Object.getOwnPropertyDescriptor(HTMLElement.prototype, 'getBoundingClientRect') || Object.getOwnPropertyDescriptor(Element.prototype, 'getBoundingClientRect');
  const fn = alt && alt.value;
  if (fn) {
    const gbcr = function getBoundingClientRect() { const r = fn.call(this); return new DOMRect(r.x, r.y, r.width, r.height); };
    const P = Object.getOwnPropertyDescriptor(HTMLElement.prototype, 'getBoundingClientRect') ? HTMLElement.prototype : Element.prototype;
    defs(P, { getBoundingClientRect: gbcr, getClientRects() { const l = new DOMRectList(); l[0] = gbcr.call(this); l.length = 1; return l; } });
  }
}
/* --- fehlende Klassen --- */
class CSSRule { get cssText() { return ''; } get parentRule() { return null; } get parentStyleSheet() { return null; } }
for (const [k, v] of Object.entries({ STYLE_RULE: 1, CHARSET_RULE: 2, IMPORT_RULE: 3, MEDIA_RULE: 4, FONT_FACE_RULE: 5, PAGE_RULE: 6, KEYFRAMES_RULE: 7, KEYFRAME_RULE: 8, NAMESPACE_RULE: 10, COUNTER_STYLE_RULE: 11, SUPPORTS_RULE: 12 })) Object.defineProperty(CSSRule, k, { value: v });
neu('CSSRule', CSSRule);
const kind = (n, B) => neu(n, { [n]: class extends (B || Object) { constructor() { illegal(); } } }[n]);
const CR = G.CSSRule;
const CGR = kind('CSSGroupingRule', CR);
for (const n of ['CSSStyleRule', 'CSSImportRule', 'CSSFontFaceRule', 'CSSKeyframeRule', 'CSSKeyframesRule', 'CSSNamespaceRule', 'CSSPageRule', 'CSSPropertyRule', 'CSSCounterStyleRule', 'CSSFontFeatureValuesRule', 'CSSFontPaletteValuesRule', 'CSSPositionTryRule', 'CSSViewTransitionRule', 'CSSNestedDeclarations', 'CSSFunctionRule']) kind(n, CR);
const CCR = kind('CSSConditionRule', CGR);
for (const n of ['CSSMediaRule', 'CSSSupportsRule', 'CSSContainerRule']) kind(n, CCR);
for (const n of ['CSSLayerBlockRule', 'CSSScopeRule', 'CSSStartingStyleRule']) kind(n, CGR);
kind('CSSLayerStatementRule', CR);
kind('CSSRuleList'); kind('MediaList'); kind('StyleSheet'); kind('StyleSheetList'); kind('CSSStyleDeclaration'); kind('CSSTransition'); kind('CSSAnimation');
for (const n of ['CSSStyleValue', 'StylePropertyMapReadOnly']) kind(n);
for (const n of ['AudioTrack', 'AudioTrackList']) kind(n);
for (const n of ['DOMStringList', 'DOMStringMap', 'HTMLAllCollection', 'HTMLFormControlsCollection', 'HTMLOptionsCollection', 'DocumentTimeline', 'AnimationTimeline', 'DOMError', 'EventCounts', 'FileList', 'FileReaderSync', 'Gamepad', 'GamepadButton', 'GamepadHapticActuator', 'GamepadTouch', 'CryptoKey', 'FileSystemHandle', 'ClipboardItem']) kind(n);
neu('FileSystemFileHandle', { FileSystemFileHandle: class extends G.FileSystemHandle { constructor() { illegal(); } } }.FileSystemFileHandle);
neu('FileSystemDirectoryHandle', { FileSystemDirectoryHandle: class extends G.FileSystemHandle { constructor() { illegal(); } } }.FileSystemDirectoryHandle);
for (const n of ['FormDataEvent', 'BlobEvent', 'GamepadEvent', 'AnimationPlaybackEvent', 'CommandEvent', 'ClipboardChangeEvent', 'AudioProcessingEvent']) {
  neu(n, { [n]: class extends Event { constructor(t, o) { super(t, o); o = o || {}; if (n === 'FormDataEvent') this.formData = o.formData; if (n === 'BlobEvent') { this.data = o.data; this.timecode = o.timecode || 0; } if (n === 'GamepadEvent') this.gamepad = o.gamepad; if (n === 'CommandEvent') { this.source = o.source || null; this.command = o.command || ''; } if (n === 'AnimationPlaybackEvent') { this.currentTime = o.currentTime === undefined ? null : o.currentTime; this.timelineTime = o.timelineTime === undefined ? null : o.timelineTime; } } } }[n]);
}
/* HTML-Elementklassen ohne eigenes Verhalten: instanceof/Konstruktorvergleiche muessen existieren */
{
  const bas = (n, B) => { if (!(n in G)) { const c = { [n]: class extends (B || HTMLElement) { constructor() { illegal(); } } }[n]; exp(n, c); } return G[n]; };
  const ME = bas('HTMLMediaElement');
  for (const t of ['HTMLVideoElement', 'HTMLAudioElement']) { const c = G[t]; if (c && Object.getPrototypeOf(c.prototype) !== ME.prototype) { Object.setPrototypeOf(c.prototype, ME.prototype); Object.setPrototypeOf(c, ME); } }
  const tags = { area: 'Area', base: 'Base', dl: 'DList', data: 'Data', datalist: 'DataList', embed: 'Embed', font: 'Font', frame: 'Frame', frameset: 'FrameSet', map: 'Map', marquee: 'Marquee', menu: 'Menu', meter: 'Meter', ins: 'Mod', del: 'Mod', object: 'Object', output: 'Output', param: 'Param', dir: 'Directory' };
  for (const [tag, n] of Object.entries(tags)) { const c = bas('HTML' + n + 'Element'); if (!(tag in tagKlassen)) tagKlassen[tag] = c.prototype; }
}
/* Attr, DocumentType, DOMImplementation, Range-Basisklassen */
{
  const Attr = neu('Attr', class Attr { constructor() { illegal(); } });
  const DocumentType = neu('DocumentType', class DocumentType { constructor() { illegal(); } });
  const DI = neu('DOMImplementation', class DOMImplementation { constructor() { illegal(); } });
  const di = Object.getOwnPropertyDescriptor(Document.prototype, 'implementation');
  if (di && di.get && !G.__implPatched) {
    const alt = di.get, cache = new WeakMap();
    Object.defineProperty(Document.prototype, 'implementation', { configurable: true, enumerable: false, get() {
      let o = cache.get(this); if (o) return o;
      const b = alt.call(this); o = Object.create(DI.prototype);
      Object.assign(o, { createHTMLDocument: b.createHTMLDocument, createDocument: b.createDocument, hasFeature: b.hasFeature,
        createDocumentType(n, p, s) { const t = Object.create(DocumentType.prototype); Object.assign(t, { name: S(n), publicId: S(p), systemId: S(s), nodeType: 10, nodeName: S(n) }); return t; } });
      for (const k of Object.keys(o)) Object.defineProperty(o, k, { enumerable: false });
      cache.set(this, o); return o;
    } });
  }
  neu('AbstractRange', class AbstractRange { constructor() { illegal(); } });
  if (!G.StaticRange) exp('StaticRange', class StaticRange extends G.AbstractRange { constructor(o) { super(); if (!o || !o.startContainer || !o.endContainer) throw new TypeError('Failed to construct \'StaticRange\': required member startContainer is undefined.'); this.startContainer = o.startContainer; this.startOffset = o.startOffset | 0; this.endContainer = o.endContainer; this.endOffset = o.endOffset | 0; this.collapsed = this.startContainer === this.endContainer && this.startOffset === this.endOffset; } });
}
/* --- crypto.subtle: Digest (SHA-1/256/384/512) und HMAC, selbst geschrieben --- */
{
  const K256 = [0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2];
  const rotr = (x, n) => (x >>> n) | (x << (32 - n));
  const pad = (d, blk, lenBytes) => { const n = d.length, t = new Uint8Array(Math.ceil((n + 1 + lenBytes) / blk) * blk); t.set(d); t[n] = 0x80; const bits = n * 8, dv = new DataView(t.buffer); dv.setUint32(t.length - 4, bits >>> 0); dv.setUint32(t.length - 8, Math.floor(bits / 4294967296)); return t; };
  const sha1 = d => {
    const t = pad(d, 64, 8), dv = new DataView(t.buffer), w = new Int32Array(80); let h0 = 0x67452301, h1 = 0xEFCDAB89 | 0, h2 = 0x98BADCFE | 0, h3 = 0x10325476, h4 = 0xC3D2E1F0 | 0;
    for (let o = 0; o < t.length; o += 64) {
      for (let i = 0; i < 16; i++) w[i] = dv.getInt32(o + i * 4);
      for (let i = 16; i < 80; i++) { const x = w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16]; w[i] = (x << 1) | (x >>> 31); }
      let a = h0, b = h1, c = h2, dd = h3, e = h4;
      for (let i = 0; i < 80; i++) { let f, k; if (i < 20) { f = (b & c) | (~b & dd); k = 0x5A827999; } else if (i < 40) { f = b ^ c ^ dd; k = 0x6ED9EBA1; } else if (i < 60) { f = (b & c) | (b & dd) | (c & dd); k = 0x8F1BBCDC | 0; } else { f = b ^ c ^ dd; k = 0xCA62C1D6 | 0; } const tmp = (((a << 5) | (a >>> 27)) + f + e + k + w[i]) | 0; e = dd; dd = c; c = (b << 30) | (b >>> 2); b = a; a = tmp; }
      h0 = (h0 + a) | 0; h1 = (h1 + b) | 0; h2 = (h2 + c) | 0; h3 = (h3 + dd) | 0; h4 = (h4 + e) | 0;
    }
    const r = new Uint8Array(20), rv = new DataView(r.buffer); [h0, h1, h2, h3, h4].forEach((x, i) => rv.setInt32(i * 4, x)); return r;
  };
  const sha256 = d => {
    const t = pad(d, 64, 8), dv = new DataView(t.buffer), w = new Int32Array(64); const H = new Int32Array([0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19]);
    for (let o = 0; o < t.length; o += 64) {
      for (let i = 0; i < 16; i++) w[i] = dv.getInt32(o + i * 4);
      for (let i = 16; i < 64; i++) { const a = w[i - 15], b = w[i - 2]; w[i] = (w[i - 16] + (rotr(a, 7) ^ rotr(a, 18) ^ (a >>> 3)) + w[i - 7] + (rotr(b, 17) ^ rotr(b, 19) ^ (b >>> 10))) | 0; }
      let [a, b, c, dd, e, f, g, h] = H;
      for (let i = 0; i < 64; i++) { const t1 = (h + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + K256[i] + w[i]) | 0, t2 = ((rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c))) | 0; h = g; g = f; f = e; e = (dd + t1) | 0; dd = c; c = b; b = a; a = (t1 + t2) | 0; }
      H[0] += a; H[1] += b; H[2] += c; H[3] += dd; H[4] += e; H[5] += f; H[6] += g; H[7] += h;
    }
    const r = new Uint8Array(32), rv = new DataView(r.buffer); for (let i = 0; i < 8; i++) rv.setInt32(i * 4, H[i]); return r;
  };
  /* SHA-512/384 mit 32-Bit-Paaren (hi, lo) */
  const K512h = [0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2, 0xca273ece, 0xd186b8c7, 0xeada7dd6, 0xf57d4f7f, 0x06f067aa, 0x0a637dc5, 0x113f9804, 0x1b710b35, 0x28db77f5, 0x32caab7b, 0x3c9ebe0a, 0x431d67c4, 0x4cc5d4be, 0x597f299c, 0x5fcb6fab, 0x6c44198c];
  const K512l = [0xd728ae22, 0x23ef65cd, 0xec4d3b2f, 0x8189dbbc, 0xf348b538, 0xb605d019, 0xaf194f9b, 0xda6d8118, 0xa3030242, 0x45706fbe, 0x4ee4b28c, 0xd5ffb4e2, 0xf27b896f, 0x3b1696b1, 0x25c71235, 0xcf692694, 0x9ef14ad2, 0x384f25e3, 0x8b8cd5b5, 0x77ac9c65, 0x592b0275, 0x6ea6e483, 0xbd41fbd4, 0x831153b5, 0xee66dfab, 0x2db43210, 0x98fb213f, 0xbeef0ee4, 0x3da88fc2, 0x930aa725, 0xe003826f, 0x0a0e6e70, 0x46d22ffc, 0x5c26c926, 0x5ac42aed, 0x9d95b3df, 0x8baf63de, 0x3c77b2a8, 0x47edaee6, 0x1482353b, 0x4cf10364, 0xbc423001, 0xd0f89791, 0x0654be30, 0xd6ef5218, 0x5565a910, 0x5771202a, 0x32bbd1b8, 0xb8d2d0c8, 0x5141ab53, 0xdf8eeb99, 0xe19b48a8, 0xc5c95a63, 0xe3418acb, 0x7763e373, 0xd6b2b8a3, 0x5defb2fc, 0x43172f60, 0xa1f0ab72, 0x1a6439ec, 0x23631e28, 0xde82bde9, 0xb2c67915, 0xe372532b, 0xea26619c, 0x21c0c207, 0xcde0eb1e, 0xee6ed178, 0x72176fba, 0xa2c898a6, 0xbef90dae, 0x131c471b, 0x23047d84, 0x40c72493, 0x15c9bebc, 0x9c100d4c, 0xcb3e42b6, 0xfc657e2a, 0x3ad6faec, 0x4a475817];
  const sha512 = (d, v384) => {
    const t = pad(d, 128, 16), dv = new DataView(t.buffer);
    const Hh = new Int32Array(v384 ? [0xcbbb9d5d, 0x629a292a, 0x9159015a, 0x152fecd8, 0x67332667, 0x8eb44a87, 0xdb0c2e0d, 0x47b5481d] : [0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19]);
    const Hl = new Int32Array(v384 ? [0xc1059ed8, 0x367cd507, 0x3070dd17, 0xf70e5939, 0xffc00b31, 0x68581511, 0x64f98fa7, 0xbefa4fa4] : [0xf3bcc908, 0x84caa73b, 0xfe94f82b, 0x5f1d36f1, 0xade682d1, 0x2b3e6c1f, 0xfb41bd6b, 0x137e2179]);
    const wh = new Int32Array(80), wl = new Int32Array(80);
    const add = (ah, al, bh, bl) => { const l = (al >>> 0) + (bl >>> 0); return [(ah + bh + (l > 4294967295 ? 1 : 0)) | 0, l | 0]; };
    for (let o = 0; o < t.length; o += 128) {
      for (let i = 0; i < 16; i++) { wh[i] = dv.getInt32(o + i * 8); wl[i] = dv.getInt32(o + i * 8 + 4); }
      for (let i = 16; i < 80; i++) {
        const xh = wh[i - 15], xl = wl[i - 15], yh = wh[i - 2], yl = wl[i - 2];
        const s0h = ((xh >>> 1) | (xl << 31)) ^ ((xh >>> 8) | (xl << 24)) ^ (xh >>> 7), s0l = ((xl >>> 1) | (xh << 31)) ^ ((xl >>> 8) | (xh << 24)) ^ ((xl >>> 7) | (xh << 25));
        const s1h = ((yh >>> 19) | (yl << 13)) ^ ((yl >>> 29) | (yh << 3)) ^ (yh >>> 6), s1l = ((yl >>> 19) | (yh << 13)) ^ ((yh >>> 29) | (yl << 3)) ^ ((yl >>> 6) | (yh << 26));
        let r = add(wh[i - 16], wl[i - 16], s0h, s0l); r = add(r[0], r[1], wh[i - 7], wl[i - 7]); r = add(r[0], r[1], s1h, s1l); wh[i] = r[0]; wl[i] = r[1];
      }
      let ah = Hh[0], al = Hl[0], bh = Hh[1], bl = Hl[1], ch = Hh[2], cl = Hl[2], dh = Hh[3], dl = Hl[3], eh = Hh[4], el = Hl[4], fh = Hh[5], fl = Hl[5], gh = Hh[6], gl = Hl[6], hh = Hh[7], hl = Hl[7];
      for (let i = 0; i < 80; i++) {
        const S1h = ((eh >>> 14) | (el << 18)) ^ ((eh >>> 18) | (el << 14)) ^ ((el >>> 9) | (eh << 23)), S1l = ((el >>> 14) | (eh << 18)) ^ ((el >>> 18) | (eh << 14)) ^ ((eh >>> 9) | (el << 23));
        const chh = (eh & fh) ^ (~eh & gh), chl = (el & fl) ^ (~el & gl);
        let r = add(hh, hl, S1h, S1l); r = add(r[0], r[1], chh, chl); r = add(r[0], r[1], K512h[i] | 0, K512l[i] | 0); r = add(r[0], r[1], wh[i], wl[i]); const t1h = r[0], t1l = r[1];
        const S0h = ((ah >>> 28) | (al << 4)) ^ ((al >>> 2) | (ah << 30)) ^ ((al >>> 7) | (ah << 25)), S0l = ((al >>> 28) | (ah << 4)) ^ ((ah >>> 2) | (al << 30)) ^ ((ah >>> 7) | (al << 25));
        const mjh = (ah & bh) ^ (ah & ch) ^ (bh & ch), mjl = (al & bl) ^ (al & cl) ^ (bl & cl);
        const t2 = add(S0h, S0l, mjh, mjl);
        hh = gh; hl = gl; gh = fh; gl = fl; fh = eh; fl = el;
        r = add(dh, dl, t1h, t1l); eh = r[0]; el = r[1];
        dh = ch; dl = cl; ch = bh; cl = bl; bh = ah; bl = al;
        r = add(t1h, t1l, t2[0], t2[1]); ah = r[0]; al = r[1];
      }
      const hs = [[ah, al], [bh, bl], [ch, cl], [dh, dl], [eh, el], [fh, fl], [gh, gl], [hh, hl]];
      for (let i = 0; i < 8; i++) { const r = add(Hh[i], Hl[i], hs[i][0], hs[i][1]); Hh[i] = r[0]; Hl[i] = r[1]; }
    }
    const n = v384 ? 48 : 64, r = new Uint8Array(64), rv = new DataView(r.buffer); for (let i = 0; i < 8; i++) { rv.setInt32(i * 8, Hh[i]); rv.setInt32(i * 8 + 4, Hl[i]); } return r.slice(0, n);
  };
  const ALG = { 'SHA-1': [sha1, 64], 'SHA-256': [sha256, 64], 'SHA-384': [d => sha512(d, true), 128], 'SHA-512': [d => sha512(d, false), 128] };
  const algName = a => { const n = S(typeof a === 'string' ? a : a && a.name).toUpperCase(); return n; };
  const hashName = a => { const n = algName(a); const m = { 'SHA1': 'SHA-1', 'SHA256': 'SHA-256', 'SHA384': 'SHA-384', 'SHA512': 'SHA-512' }; return m[n] || n; };
  const bytes = d => { if (d instanceof ArrayBuffer) return new Uint8Array(d); if (ArrayBuffer.isView(d)) return new Uint8Array(d.buffer, d.byteOffset, d.byteLength); throw new TypeError('Failed to execute \'digest\' on \'SubtleCrypto\': parameter 2 is not of type \'ArrayBuffer\'.'); };
  const hmac = (h, key, msg) => { const [fn, blk] = ALG[h]; let k = key.length > blk ? fn(key) : key; const kp = new Uint8Array(blk); kp.set(k); const i = new Uint8Array(blk + msg.length), o = new Uint8Array(blk + fn(new Uint8Array(0)).length); for (let x = 0; x < blk; x++) { i[x] = kp[x] ^ 0x36; o[x] = kp[x] ^ 0x5c; } i.set(msg, blk); o.set(fn(i), blk); return fn(o); };
  const nope = (m, n = 'NotSupportedError') => Promise.reject(new DOMException(m, n));
  const CK = G.CryptoKey;
  const subtle = {
    digest(a, d) { try { const h = hashName(a); if (!ALG[h]) return nope('Unrecognized name.'); const b = bytes(d); return Promise.resolve(ALG[h][0](b).buffer); } catch (e) { return Promise.reject(e); } },
    importKey(fmt, data, alg, ext, usages) {
      try {
        if (fmt !== 'raw') return nope('Unsupported import format: ' + fmt);
        const n = algName(alg);
        if (n !== 'HMAC' && n !== 'PBKDF2') return nope('Unsupported algorithm: ' + n);
        const k = Object.create(CK.prototype); const raw = new Uint8Array(bytes(data));
        Object.assign(k, { type: n === 'HMAC' ? 'secret' : 'secret', extractable: !!ext, algorithm: n === 'HMAC' ? { name: 'HMAC', hash: { name: hashName(alg.hash) }, length: raw.length * 8 } : { name: 'PBKDF2' }, usages: Array.from(usages || []) });
        Object.defineProperty(k, '_raw', { value: raw, enumerable: false });
        if (n === 'HMAC' && !ALG[k.algorithm.hash.name]) return nope('Unrecognized name.');
        return Promise.resolve(k);
      } catch (e) { return Promise.reject(e); }
    },
    exportKey(fmt, k) { if (fmt !== 'raw' || !k._raw) return nope('Unsupported export format.'); if (!k.extractable) return nope('key is not extractable', 'InvalidAccessError'); return Promise.resolve(k._raw.slice().buffer); },
    sign(alg, k, d) { try { if (algName(alg) !== 'HMAC' || !k._raw) return nope('Unsupported algorithm.'); return Promise.resolve(hmac(k.algorithm.hash.name, k._raw, bytes(d)).buffer); } catch (e) { return Promise.reject(e); } },
    verify(alg, k, sig, d) { return subtle.sign(alg, k, d).then(m => { const a = new Uint8Array(m), b = bytes(sig); if (a.length !== b.length) return false; let r = 0; for (let i = 0; i < a.length; i++) r |= a[i] ^ b[i]; return r === 0; }); },
    deriveBits(alg, k, len) {
      try {
        if (algName(alg) !== 'PBKDF2' || !k._raw) return nope('Unsupported algorithm.');
        const h = hashName(alg.hash), salt = bytes(alg.salt), it = alg.iterations | 0, hl = ALG[h][0](new Uint8Array(0)).length, out = new Uint8Array(Math.ceil(len / 8 / hl) * hl);
        for (let b = 1, p = 0; p < out.length; b++, p += hl) {
          const s = new Uint8Array(salt.length + 4); s.set(salt); new DataView(s.buffer).setUint32(salt.length, b);
          let u = hmac(h, k._raw, s); const t = u.slice();
          for (let i = 1; i < it; i++) { u = hmac(h, k._raw, u); for (let x = 0; x < hl; x++) t[x] ^= u[x]; }
          out.set(t, p);
        }
        return Promise.resolve(out.slice(0, len >> 3).buffer);
      } catch (e) { return Promise.reject(e); }
    },
    generateKey() { return nope('Algorithm is not supported in this browser.'); }, encrypt() { return nope('Algorithm is not supported in this browser.'); }, decrypt() { return nope('Algorithm is not supported in this browser.'); },
    deriveKey() { return nope('Algorithm is not supported in this browser.'); }, wrapKey() { return nope('Algorithm is not supported in this browser.'); }, unwrapKey() { return nope('Algorithm is not supported in this browser.'); },
  };
  const SC = neu('SubtleCrypto', class SubtleCrypto { constructor() { illegal(); } });
  Object.setPrototypeOf(subtle, SC.prototype);
  for (const k of Object.keys(subtle)) Object.defineProperty(subtle, k, { enumerable: false });
  const Cr = neu('Crypto', class Crypto { constructor() { illegal(); } });
  Object.setPrototypeOf(G.crypto, Cr.prototype);
  Object.defineProperty(G.crypto, 'subtle', { value: subtle, configurable: true, enumerable: false, writable: false });
  G.__sha = { sha1, sha256, sha512 };
}
/* --- matchMedia: echte Auswertung der haeufigen Merkmale --- */
{
  const wert = (l) => { l = S(l).trim().toLowerCase(); let m = /^(-?[\d.]+)(px|em|rem|dppx|x|dpi|dpcm)?$/.exec(l); if (!m) return null; let v = parseFloat(m[1]); const u = m[2] || ''; if (u === 'em' || u === 'rem') v *= 16; else if (u === 'dpi') v /= 96; else if (u === 'dpcm') v /= 96 / 2.54; return v; };
  const merkmal = (n, v) => {
    const w = G.innerWidth || 0, h = G.innerHeight || 0, dpr = G.devicePixelRatio || 1;
    const cmp = (x) => { const m = /^(min|max)-(.*)$/.exec(n); const base = m ? m[2] : n; let cur; switch (base) { case 'width': case 'device-width': cur = w; break; case 'height': case 'device-height': cur = h; break; case 'resolution': cur = dpr; break; case 'aspect-ratio': case 'device-aspect-ratio': cur = w / (h || 1); break; case 'color': cur = 8; break; case 'monochrome': cur = 0; break; default: return undefined; }
      if (v === undefined) return cur !== 0; let t; if (base.indexOf('aspect') >= 0) { const q = /^(\d+)\s*\/\s*(\d+)$/.exec(v); t = q ? q[1] / q[2] : parseFloat(v); } else t = wert(v); if (t === null || t !== t) return false; return m ? (m[1] === 'min' ? cur >= t : cur <= t) : cur === t; };
    const r = cmp(); if (r !== undefined) return r;
    switch (n) {
      case 'orientation': return v === (w >= h ? 'landscape' : 'portrait');
      case 'prefers-color-scheme': return v === 'light';
      case 'prefers-reduced-motion': return v === 'no-preference';
      case 'prefers-reduced-transparency': return v === 'no-preference';
      case 'prefers-contrast': return v === 'no-preference';
      case 'prefers-reduced-data': return v === 'no-preference';
      case 'forced-colors': return v === 'none';
      case 'inverted-colors': return v === 'none';
      case 'hover': case 'any-hover': return v === undefined ? true : v === 'hover';
      case 'pointer': case 'any-pointer': return v === undefined ? true : v === 'fine';
      case 'display-mode': return v === 'browser';
      case 'scripting': return v === 'enabled';
      case 'update': return v === 'fast';
      case 'overflow-block': return v === 'scroll'; case 'overflow-inline': return v === 'scroll';
      case 'color-gamut': return v === 'srgb';
      case 'dynamic-range': return v === 'standard';
      case '-webkit-min-device-pixel-ratio': return dpr >= parseFloat(v);
      case '-webkit-max-device-pixel-ratio': return dpr <= parseFloat(v);
      case '-webkit-device-pixel-ratio': return dpr === parseFloat(v);
    }
    return false;
  };
  const einzel = (s) => {
    s = s.trim(); if (!s) return true;
    let neg = false, m = /^(not|only)\s+(.*)$/.exec(s); if (m) { neg = m[1] === 'not'; s = m[2]; }
    const teile = s.split(/\s+and\s+/); let ok = true;
    for (let t of teile) {
      t = t.trim(); if (/^(all|screen)$/.test(t)) continue; if (/^(print|speech|tv|projection|handheld|braille|embossed|aural|tty)$/.test(t)) { ok = false; continue; }
      const p = /^\(\s*([a-z-]+)\s*(?::\s*([^)]*?))?\s*\)$/.exec(t);
      if (p) { if (!merkmal(p[1], p[2] === undefined ? undefined : p[2].trim())) ok = false; continue; }
      const rg = /^\(\s*(?:([\d.]+\w*)\s*(<=|<|>=|>)\s*)?([a-z-]+)\s*(?:(<=|<|>=|>|=)\s*([\d.]+\w*))?\s*\)$/.exec(t);
      if (rg) { const cur = (rg[3] === 'width' ? (G.innerWidth || 0) : rg[3] === 'height' ? (G.innerHeight || 0) : NaN); const chk = (a, op, b) => op === '<' ? a < b : op === '<=' ? a <= b : op === '>' ? a > b : op === '>=' ? a >= b : a === b; if (cur !== cur) { ok = false; continue; } if (rg[1] && !chk(wert(rg[1]), rg[2], cur)) ok = false; if (rg[4] && !chk(cur, rg[4], wert(rg[5]))) ok = false; continue; }
      ok = false;
    }
    return neg ? !ok : ok;
  };
  const auswerten = q => S(q).split(',').some(einzel);
  class MediaQueryListEvent extends Event { constructor(t, o) { super(t, o); o = o || {}; this.media = o.media || ''; this.matches = !!o.matches; } }
  neu('MediaQueryListEvent', MediaQueryListEvent);
  class MediaQueryList extends EventTarget {
    constructor(q) { super(); this._q = S(q); this.onchange = null; }
    get media() { return this._q; } get matches() { return auswerten(this._q); }
    addListener(f) { if (f) this.addEventListener('change', f); } removeListener(f) { if (f) this.removeEventListener('change', f); }
  }
  neu('MediaQueryList', MediaQueryList);
  exp('matchMedia', q => new MediaQueryList(q));
}
}
