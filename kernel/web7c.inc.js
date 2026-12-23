// SPDX-License-Identifier: MPL-2.0
// Copyright (c) 2026 Quadrat
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
/* ───────── Chromium-Abgleich Runde 7c: Web Components / CSS / Bedienelemente ─────────
   CSSStyleSheet (echte Regeln, document.styleSheets, style.sheet, adoptedStyleSheets am Dokument), FontFace/document.fonts (nur Schnittstelle),
   <dialog> (show/showModal/close), Popover, Vollbild, ElementInternals, CSS.registerProperty, CSS.highlights, CSS Typed OM (Grundlagen). */
{
const dex = (m, n) => new DOMException(m, n);
const ill = () => { throw new TypeError('Illegal constructor'); };
const frei = (o, k, v) => Object.defineProperty(o, k, { value: v, writable: true, configurable: true, enumerable: true });
const DOC = () => G.document;
const stehtImDok = el => !!el && el.isConnected;

/* ======== getComputedStyle: echte Werte aus dem Stil des letzten Layoutdurchlaufs ======== */
{
  const alt = G.getComputedStyle;
  const NAMEN = ['display', 'position', 'visibility', 'opacity', 'color', 'background-color', 'z-index', 'float', 'clear', 'overflow', 'overflow-x', 'overflow-y', 'box-sizing', 'text-align', 'white-space', 'text-transform', 'vertical-align', 'font-size', 'font-weight', 'font-style', 'font-family', 'line-height', 'letter-spacing', 'text-decoration-line', 'width', 'height', 'min-width', 'max-width', 'min-height', 'max-height', 'margin-top', 'margin-right', 'margin-bottom', 'margin-left', 'padding-top', 'padding-right', 'padding-bottom', 'padding-left', 'top', 'right', 'bottom', 'left', 'border-top-width', 'border-right-width', 'border-bottom-width', 'border-left-width', 'border-top-style', 'border-right-style', 'border-bottom-style', 'border-left-style', 'border-top-color', 'border-right-color', 'border-bottom-color', 'border-left-color', 'border-radius', 'flex-direction', 'flex-wrap', 'flex-grow', 'flex-shrink', 'order', 'justify-content', 'align-items', 'transform', 'content', 'list-style-type', 'background-image', 'box-shadow', 'filter', 'cursor'];
  const kebab = k => k.replace(/[A-Z]/g, c => '-' + c.toLowerCase());
  exp('getComputedStyle', function getComputedStyle(el, pseudo) {
    if (!el || el.nodeType !== 1) throw new TypeError("Failed to execute 'getComputedStyle' on 'Window': parameter 1 is not of type 'Element'.");
    const fb = alt(el); const pseudoElem = pseudo && /^::?(before|after|first-line|first-letter|marker|placeholder|selection|backdrop)$/.test(S(pseudo));
    const lesen = (n) => {
      n = kebab(S(n)); if (pseudoElem) return '';
      if (n === 'css-float') n = 'float';
      if (!el.isConnected) return '';
      const v = D.cstil(el, n); if (v !== undefined) return v;
      const f = fb.getPropertyValue ? fb.getPropertyValue(n) : ''; return f || '';
    };
    return new Proxy({}, {
      get(t, k) {
        if (typeof k === 'symbol') return k === Symbol.iterator ? function* () { for (const n of NAMEN) yield n; } : undefined;
        if (k === 'getPropertyValue') return lesen; if (k === 'getPropertyPriority') return () => '';
        if (k === 'length') return NAMEN.length; if (k === 'item') return i => NAMEN[i] || ''; if (k === 'cssText') return ''; if (k === 'parentRule') return null;
        if (k === 'setProperty' || k === 'removeProperty') return () => { throw dex("Failed to execute '" + k + "' on 'CSSStyleDeclaration': These styles are computed, and therefore the '" + k + "' property is read-only.", 'NoModificationAllowedError'); };
        if (k === 'constructor') return G.CSSStyleDeclaration; if (k === 'toString') return () => '[object CSSStyleDeclaration]';
        if (/^\d+$/.test(k)) return NAMEN[+k];
        return lesen(k);
      },
      set() { throw dex("Failed to set a property on 'CSSStyleDeclaration': These styles are computed, and therefore the property is read-only.", 'NoModificationAllowedError'); },
      has(t, k) { return typeof k === 'string' && (NAMEN.includes(kebab(k)) || k === 'getPropertyValue' || k === 'length'); },
      ownKeys() { return NAMEN.slice(); }, getOwnPropertyDescriptor(t, k) { return typeof k === 'string' && NAMEN.includes(k) ? { value: lesen(k), enumerable: true, configurable: true } : undefined; },
    });
  });
}

/* ======== CSSStyleSheet ======== */
const ersteKlammer = (s, i) => { let d = 0, q = 0; for (; i < s.length; i++) { const c = s[i]; if (q) { if (c === '\\') i++; else if (c === q) q = 0; continue; } if (c === '"' || c === "'") q = c; else if (c === '{') d++; else if (c === '}') { d--; if (d <= 0) return i; } } return -1; };
const regelnTeilen = (t) => {
  t = S(t).replace(/\/\*[\s\S]*?\*\//g, ''); const r = []; let i = 0;
  while (i < t.length) {
    while (i < t.length && /\s/.test(t[i])) i++; if (i >= t.length) break;
    let q = 0, j = i; for (; j < t.length; j++) { const c = t[j]; if (q) { if (c === '\\') j++; else if (c === q) q = 0; continue; } if (c === '"' || c === "'") q = c; else if (c === '{' || c === ';') break; }
    if (j >= t.length) { const rest = t.slice(i).trim(); if (rest) r.push(rest); break; }
    if (t[j] === ';') { r.push(t.slice(i, j + 1).trim()); i = j + 1; continue; }
    const e = ersteKlammer(t, j); if (e < 0) { r.push(t.slice(i).trim() + '}'); break; } r.push(t.slice(i, e + 1).trim()); i = e + 1;
  }
  return r;
};
const deklarationen = (t) => { const o = []; for (const d of S(t).split(/;(?![^(]*\))/)) { const i = d.indexOf(':'); if (i > 0) { let v = d.slice(i + 1).trim(); const imp = /!\s*important\s*$/i.test(v); if (imp) v = v.replace(/!\s*important\s*$/i, '').trim(); o.push([d.slice(0, i).trim().toLowerCase(), v, imp]); } } return o; };
const stilDekl = (txt, hinweis) => {
  const d = Object.create(G.CSSStyleDeclaration.prototype); const l = deklarationen(txt);
  Object.defineProperties(d, {
    cssText: { get() { return l.map(x => x[0] + ': ' + x[1] + (x[2] ? ' !important' : '') + ';').join(' '); }, set(v) { l.length = 0; l.push(...deklarationen(v)); hinweis && hinweis(); }, enumerable: true, configurable: true },
    length: { get() { return l.length; }, enumerable: true, configurable: true },
    getPropertyValue: { value(k) { const x = l.find(y => y[0] === S(k).toLowerCase()); return x ? x[1] : ''; } },
    getPropertyPriority: { value(k) { const x = l.find(y => y[0] === S(k).toLowerCase()); return x && x[2] ? 'important' : ''; } },
    setProperty: { value(k, v, p) { k = S(k).toLowerCase(); const i = l.findIndex(y => y[0] === k); const e = [k, S(v), p === 'important']; if (i >= 0) l[i] = e; else l.push(e); hinweis && hinweis(); } },
    removeProperty: { value(k) { k = S(k).toLowerCase(); const i = l.findIndex(y => y[0] === k); if (i < 0) return ''; const v = l[i][1]; l.splice(i, 1); hinweis && hinweis(); return v; } },
    item: { value(i) { return l[i] ? l[i][0] : ''; } },
    parentRule: { value: null },
  });
  l.forEach((x, i) => Object.defineProperty(d, i, { get() { return l[i] ? l[i][0] : undefined; }, configurable: true, enumerable: true }));
  return new Proxy(d, {
    get(t, k, r) { if (typeof k === 'string' && !(k in t) && /^[a-z]+([A-Z][a-z]*)*$/.test(k)) { const x = l.find(y => y[0] === k.replace(/[A-Z]/g, c => '-' + c.toLowerCase())); return x ? x[1] : ''; } return Reflect.get(t, k, r); },
    set(t, k, v) { if (typeof k === 'string' && !(k in t) && /^[a-z]+([A-Z][a-z]*)*$/.test(k)) { t.setProperty(k.replace(/[A-Z]/g, c => '-' + c.toLowerCase()), v); return true; } return Reflect.set(t, k, v); },
  });
};
const regelObjekt = (txt, blatt, eltern) => {
  txt = S(txt).trim(); let typ = 0, Kl = 'CSSRule';
  const m = /^@([\w-]+)/.exec(txt); const at = m ? m[1].toLowerCase() : null;
  if (!at) { typ = 1; Kl = 'CSSStyleRule'; } else if (at === 'media') { typ = 4; Kl = 'CSSMediaRule'; } else if (at === 'font-face') { typ = 5; Kl = 'CSSFontFaceRule'; } else if (at === 'keyframes' || at === '-webkit-keyframes') { typ = 7; Kl = 'CSSKeyframesRule'; } else if (at === 'import') { typ = 3; Kl = 'CSSImportRule'; } else if (at === 'supports') { typ = 12; Kl = 'CSSSupportsRule'; } else if (at === 'namespace') { typ = 10; Kl = 'CSSNamespaceRule'; } else if (at === 'page') { typ = 6; Kl = 'CSSPageRule'; } else if (at === 'layer') Kl = 'CSSLayerBlockRule'; else if (at === 'container') Kl = 'CSSContainerRule'; else if (at === 'property') Kl = 'CSSPropertyRule';
  const o = Object.create((G[Kl] || G.CSSRule).prototype);
  const k = txt.indexOf('{'); const kopf = (k < 0 ? txt.replace(/;$/, '') : txt.slice(0, k)).trim(); const rumpf = k < 0 ? '' : txt.slice(k + 1, txt.lastIndexOf('}'));
  Object.defineProperties(o, { type: { value: typ, enumerable: true }, cssText: { get() { return txt; }, enumerable: true }, parentRule: { value: eltern || null, enumerable: true }, parentStyleSheet: { get() { return blatt; }, enumerable: true } });
  if (typ === 1 || typ === 5 || typ === 6) { Object.defineProperty(o, 'style', { value: stilDekl(rumpf), enumerable: true }); if (typ === 1) Object.defineProperty(o, 'selectorText', { value: kopf, writable: true, enumerable: true }); }
  if (typ === 4 || typ === 12 || at === 'layer' || at === 'container') { const sub = regelnTeilen(rumpf).map(r => regelObjekt(r, blatt, o)); const list = rl(sub); Object.defineProperty(o, 'cssRules', { value: list, enumerable: true }); if (typ === 4) { Object.defineProperty(o, 'media', { value: { mediaText: kopf.replace(/^@media\s*/i, ''), length: 1, toString() { return this.mediaText; } }, enumerable: true }); Object.defineProperty(o, 'conditionText', { value: kopf.replace(/^@media\s*/i, ''), enumerable: true }); } if (typ === 12) Object.defineProperty(o, 'conditionText', { value: kopf.replace(/^@supports\s*/i, ''), enumerable: true }); o.insertRule = function (r, i) { return 0; }; o.deleteRule = function () { }; }
  if (typ === 7) { Object.defineProperty(o, 'name', { value: kopf.replace(/^@[\w-]+\s*/, ''), enumerable: true }); Object.defineProperty(o, 'cssRules', { value: rl(regelnTeilen(rumpf).map(r => regelObjekt(r, blatt, o))), enumerable: true }); }
  if (typ === 3) Object.defineProperty(o, 'href', { value: (/url\(\s*["']?([^"')]+)/.exec(kopf) || /["']([^"']+)/.exec(kopf) || [0, ''])[1], enumerable: true });
  return o;
};
const rl = (arr) => { const l = Object.create(G.CSSRuleList.prototype); Object.defineProperty(l, 'length', { value: arr.length }); arr.forEach((r, i) => Object.defineProperty(l, i, { value: r, enumerable: true })); Object.defineProperty(l, 'item', { value(i) { return arr[i] || null; } }); Object.defineProperty(l, Symbol.iterator, { value() { return arr[Symbol.iterator](); } }); return l; };

const BLATT = new WeakMap();   /* Element -> Blatt */
class CSSStyleSheet {
  constructor(o) { o = o || {}; hide(this, '_k', true); hide(this, '_r', []); hide(this, '_eig', new Set()); hide(this, '_el', null); this.disabled = !!o.disabled; hide(this, '_media', o.media === undefined ? '' : (typeof o.media === 'string' ? o.media : S(o.media))); hide(this, '_base', o.baseURL || null); hide(this, '_cache', null); }
  get type() { return 'text/css'; } get href() { return this._href || null; } get title() { return null; }
  get ownerNode() { return this._el; } get ownerRule() { return null; } get parentStyleSheet() { return null; }
  get media() { const m = this._media; return { mediaText: m, length: m ? 1 : 0, toString() { return m; }, appendMedium() { }, deleteMedium() { } }; }
  _text() { return this._el ? (this._el.textContent || '') : this._r.join('\n'); }
  _setzen(t) { if (this._el) this._el.textContent = t; else { this._r = regelnTeilen(t); this._anwenden(); } this._cache = null; }
  _anwenden() { for (const w of [...this._eig]) anwenden(w); }
  _liste() { return this._el ? regelnTeilen(this._el.textContent || '') : this._r; }
  get cssRules() {
    if (this._el && this._el.tagName === 'LINK') return rl([]);
    const roh = this._liste(); const key = roh.join('\u0000'); if (this._cache && this._cache.k === key) return this._cache.l;
    const l = rl(roh.map(r => regelObjekt(r, this))); this._cache = { k: key, l }; return l;
  }
  get rules() { return this.cssRules; }
  insertRule(regel, idx) {
    regel = S(regel).trim(); idx = idx === undefined ? 0 : idx >>> 0; const roh = this._liste().slice();
    if (idx > roh.length) throw dex("Failed to execute 'insertRule' on 'CSSStyleSheet': The index provided (" + idx + ") is larger than the maximum index (" + roh.length + ').', 'IndexSizeError');
    const t = regelnTeilen(regel); if (t.length !== 1 || (!/^@/.test(regel) && !/\{[\s\S]*\}\s*$/.test(regel))) throw dex("Failed to execute 'insertRule' on 'CSSStyleSheet': Failed to parse the rule '" + regel + "'.", 'SyntaxError');
    roh.splice(idx, 0, t[0]); this._setzen(roh.join('\n')); return idx;
  }
  deleteRule(idx) { const roh = this._liste().slice(); idx >>>= 0; if (idx >= roh.length) throw dex("Failed to execute 'deleteRule' on 'CSSStyleSheet': The index provided (" + idx + ") is larger than the maximum index (" + (roh.length - 1) + ').', 'IndexSizeError'); roh.splice(idx, 1); this._setzen(roh.join('\n')); }
  addRule(sel, st, idx) { this.insertRule(S(sel) + '{' + S(st) + '}', idx === undefined ? this._liste().length : idx); return -1; }
  removeRule(i) { this.deleteRule(i || 0); }
  replaceSync(t) { if (!this._k) throw dex("Failed to execute 'replaceSync' on 'CSSStyleSheet': Can't call replaceSync on non-constructed CSSStyleSheets.", 'NotAllowedError'); this._setzen(S(t).replace(/@import[^;]*;/g, '')); }
  replace(t) { if (!this._k) return Promise.reject(dex("Failed to execute 'replace' on 'CSSStyleSheet': Can't call replace on non-constructed CSSStyleSheets.", 'NotAllowedError')); try { this.replaceSync(t); } catch (e) { return Promise.reject(e); } return Promise.resolve(this); }
}
Object.setPrototypeOf(CSSStyleSheet.prototype, G.StyleSheet ? G.StyleSheet.prototype : Object.prototype);
const blattVon = (el) => { let b = BLATT.get(el); if (!b) { b = Object.create(CSSStyleSheet.prototype); hide(b, '_k', false); hide(b, '_r', []); hide(b, '_eig', new Set()); hide(b, '_el', el); hide(b, '_media', el.getAttribute && el.getAttribute('media') || ''); hide(b, '_cache', null); hide(b, '_base', null); if (el.tagName === 'LINK') hide(b, '_href', el.href || null); b.disabled = false; BLATT.set(el, b); } return b; };
exp('CSSStyleSheet', CSSStyleSheet);
const sheetGet = { get() { return (this.tagName === 'STYLE' || (this.tagName === 'LINK' && /stylesheet/i.test(this.getAttribute('rel') || ''))) && this.isConnected ? blattVon(this) : null; }, configurable: true, enumerable: true };
Object.defineProperty(HTMLElement.prototype, 'sheet', sheetGet);
const listeBlaetter = () => { const l = []; for (const e of D.suche(DOC(), 'style,link', 0)) { if (e.tagName === 'STYLE' && e.hasAttribute('data-w95-adopted')) continue; if (e.tagName === 'LINK' && !/stylesheet/i.test(e.getAttribute('rel') || '')) continue; l.push(blattVon(e)); } const sl = Object.create(G.StyleSheetList.prototype); l.forEach((b, i) => Object.defineProperty(sl, i, { value: b, enumerable: true })); Object.defineProperty(sl, 'length', { value: l.length }); Object.defineProperty(sl, 'item', { value(i) { return l[i] || null; } }); Object.defineProperty(sl, Symbol.iterator, { value() { return l[Symbol.iterator](); } }); return sl; };
try { Object.defineProperty(HTMLDocument.prototype, 'styleSheets', { get() { return listeBlaetter(); }, configurable: true, enumerable: true }); } catch (e) { }

/* ======== adoptedStyleSheets (Dokument und Schatten) ======== */
const anwenden = (root) => {
  const liste = root._adopt || []; const text = liste.map(s => (s && s._liste ? s._liste().join('\n') : '')).join('\n');
  if (root === DOC()) {
    let st = root._adoptEl; if (!st || !st.isConnected) { if (!text) return; st = DOC().createElement('style'); st.setAttribute('data-w95-adopted', ''); (DOC().head || DOC().documentElement).appendChild(st); hide(root, '_adoptEl', st); }
    if (st.textContent !== text) st.textContent = text;
  } else D.schatten(root, 3, text);
};
const adoptSetzen = (root, l) => {
  if (l === null || typeof l !== 'object' || typeof l.length !== 'number') throw new TypeError("Failed to set the 'adoptedStyleSheets' property on '" + (root === DOC() ? 'Document' : 'ShadowRoot') + "': The provided value cannot be converted to a sequence.");
  const arr = Array.from(l); for (const s of arr) { if (!(s instanceof CSSStyleSheet) || !s._k) throw new TypeError("Failed to set the 'adoptedStyleSheets' property on '" + (root === DOC() ? 'Document' : 'ShadowRoot') + "': Failed to convert value to 'CSSStyleSheet'."); }
  for (const s of root._adopt || []) s._eig.delete(root); for (const s of arr) s._eig.add(root);
  let geplant = false; const neu = () => { if (geplant) return; geplant = true; Promise.resolve().then(() => { geplant = false; for (const s of root._adopt || []) s._eig.add(root); anwenden(root); }); };
  root._adopt = new Proxy(arr, { set(t, k, v) { t[k] = v; neu(); return true; }, deleteProperty(t, k) { delete t[k]; neu(); return true; } });
  anwenden(root);
};
Object.defineProperty(HTMLDocument.prototype, 'adoptedStyleSheets', { get() { if (!this._adopt) hide(this, '_adopt', new Proxy([], { set(t, k, v) { t[k] = v; adoptSetzen(DOC(), t); return true; } })); return this._adopt; }, set(l) { adoptSetzen(this, l); }, configurable: true, enumerable: true });
defs(ShadowRoot.prototype, { get adoptedStyleSheets() { if (!this._adopt) hide(this, '_adopt', []); return this._adopt; }, set adoptedStyleSheets(l) { adoptSetzen(this, l); } });

/* ======== FontFace / document.fonts (nur Schnittstelle, die Schrift wird nicht nachgeladen) ======== */
class FontFace {
  constructor(family, source, d) {
    if (arguments.length < 2) throw new TypeError("Failed to construct 'FontFace': 2 arguments required, but only " + arguments.length + ' present.');
    d = d || {}; hide(this, '_s', source); hide(this, '_st', 'unloaded'); hide(this, '_p', null);
    this.family = S(family); for (const [k, v] of [['style', 'normal'], ['weight', 'normal'], ['stretch', 'normal'], ['unicodeRange', 'U+0-10FFFF'], ['variant', 'normal'], ['featureSettings', 'normal'], ['variationSettings', 'normal'], ['display', 'auto'], ['ascentOverride', 'normal'], ['descentOverride', 'normal'], ['lineGapOverride', 'normal'], ['sizeAdjust', '100%']]) this[k] = d[k] === undefined ? v : S(d[k]);
    if (typeof source !== 'string' && !(source instanceof ArrayBuffer) && !ArrayBuffer.isView(source)) throw dex("Failed to construct 'FontFace': The source provided is not a valid CSS src descriptor.", 'SyntaxError');
    if (typeof source !== 'string') { this._st = 'loading'; this._p = Promise.resolve(this).then(f => { f._st = 'loaded'; return f; }); this._p.catch(() => { }); this._st = 'loaded'; }
    this.loaded = this._p || new Promise(() => { });
  }
  get status() { return this._st; }
  load() {
    if (this._p) return this._p;
    this._st = 'loading'; const m = /url\(\s*["']?([^"')]+)["']?\s*\)/.exec(this._s);
    this._p = (m ? G.fetch(m[1]).then(r => { if (!r.ok) throw dex('A network error occurred.', 'NetworkError'); return r.arrayBuffer(); }) : Promise.reject(dex('The source is not loadable.', 'SyntaxError'))).then(() => { this._st = 'loaded'; return this; }, e => { this._st = 'error'; throw e; });
    this._p.catch(() => { }); this.loaded = this._p; return this._p;
  }
}
const FFL = new Set();
const famListe = (font) => { const m = /(?:^|\s)\d[\w.%]*(?:\/[\w.%]+)?\s+(.+)$/.exec(S(font).trim()); return (m ? m[1] : S(font)).split(',').map(x => x.trim().replace(/^["']|["']$/g, '')); };
class FontFaceSet extends EventTarget {
  constructor() { ill(); }
  get size() { return FFL.size; } get status() { return [...FFL].some(f => f._st === 'loading') ? 'loading' : 'loaded'; }
  get ready() { return Promise.resolve(this); }
  add(f) { if (!(f instanceof FontFace)) throw new TypeError("Failed to execute 'add' on 'FontFaceSet': parameter 1 is not of type 'FontFace'."); FFL.add(f); return this; }
  delete(f) { return FFL.delete(f); } clear() { FFL.clear(); } has(f) { return FFL.has(f); }
  forEach(cb, t) { for (const f of FFL) cb.call(t, f, f, this); }
  values() { return FFL.values(); } keys() { return FFL.values(); } entries() { return [...FFL].map(f => [f, f])[Symbol.iterator](); } [Symbol.iterator]() { return FFL.values(); }
  load(font, text) { const l = famListe(font); return Promise.all([...FFL].filter(f => l.includes(f.family.replace(/["']/g, ''))).map(f => f.load())); }
  check(font) { const l = famListe(font); const fs = [...FFL].filter(f => l.includes(f.family.replace(/["']/g, ''))); return fs.every(f => f._st === 'loaded'); }
}
const ffs = Object.create(FontFaceSet.prototype); try { const t = new EventTarget(); for (const k of Reflect.ownKeys(t)) Object.defineProperty(ffs, k, Object.getOwnPropertyDescriptor(t, k)); } catch (e) { }
exp('FontFace', FontFace); exp('FontFaceSet', FontFaceSet);
Object.defineProperty(HTMLDocument.prototype, 'fonts', { get() { return ffs; }, configurable: true, enumerable: true });

/* ======== <dialog> ======== */
const DP = tagKlassen.dialog || G.HTMLDialogElement.prototype;
const MODAL = [];
const feuer = (el, typ, o) => dispatch(el, new Event(typ, o));
const dlgSchliessen = (d, rv) => {
  if (!d.hasAttribute('open')) return;
  d.removeAttribute('open'); d.removeAttribute('data-w95-modal'); const i = MODAL.indexOf(d); if (i >= 0) MODAL.splice(i, 1);
  if (rv !== undefined) d._rv = S(rv);
  addT(() => feuer(d, 'close'), 0, [], 0);
};
defs(DP, {
  get open() { return this.hasAttribute('open'); }, set open(v) { if (v) this.setAttribute('open', ''); else this.removeAttribute('open'); },
  get returnValue() { return this._rv === undefined ? '' : this._rv; }, set returnValue(v) { this._rv = S(v); },
  get closedBy() { return this.getAttribute('closedby') || 'closerequest'; }, set closedBy(v) { this.setAttribute('closedby', S(v)); },
  show() { if (this.hasAttribute('open')) { if (this.hasAttribute('data-w95-modal')) throw dex("Failed to execute 'show' on 'HTMLDialogElement': The dialog is already open as a modal dialog, and therefore cannot be opened as a non-modal dialog.", 'InvalidStateError'); return; } this.setAttribute('open', ''); },
  showModal() {
    if (this.hasAttribute('open')) { if (!this.hasAttribute('data-w95-modal')) throw dex("Failed to execute 'showModal' on 'HTMLDialogElement': The dialog is already open as a non-modal dialog, and therefore cannot be opened as a modal dialog.", 'InvalidStateError'); return; }
    if (!this.isConnected) throw dex("Failed to execute 'showModal' on 'HTMLDialogElement': The element is not in a Document.", 'InvalidStateError');
    if (this.hasAttribute('popover') && this.hasAttribute('data-w95-po')) throw dex("Failed to execute 'showModal' on 'HTMLDialogElement': The dialog is already open as a popover.", 'InvalidStateError');
    this.setAttribute('open', ''); this.setAttribute('data-w95-modal', ''); MODAL.push(this);
    const f = this.querySelector('[autofocus]') || this.querySelector('button,input,select,textarea,a[href],[tabindex]'); if (f && f.focus) { try { f.focus(); } catch (e) { } }
  },
  close(rv) { dlgSchliessen(this, rv); },
  requestClose(rv) { if (!this.hasAttribute('open')) return; if (dispatch(this, new Event('cancel', { cancelable: true }))) dlgSchliessen(this, rv); },
});

/* ======== Popover ======== */
const POPEN = [];
const popZustand = el => { let v = el.getAttribute('popover'); if (v === null) return null; v = v.toLowerCase(); return v === 'manual' ? 'manual' : v === 'hint' ? 'hint' : 'auto'; };
class ToggleEvent extends Event { constructor(t, o) { super(t, o); frei(this, 'oldState', (o && o.oldState) || ''); frei(this, 'newState', (o && o.newState) || ''); } }
exp('ToggleEvent', ToggleEvent);
const popPruefen = (el, wo) => { if (popZustand(el) === null) throw dex("Failed to execute '" + wo + "' on 'HTMLElement': The element has no popover attribute defined.", 'NotSupportedError'); };
const popZeigen = (el, quelle) => {
  if (el.hasAttribute('data-w95-po')) return;
  if (!el.isConnected) throw dex("Failed to execute 'showPopover' on 'HTMLElement': Invalid on disconnected popover elements.", 'InvalidStateError');
  if (!dispatch(el, new ToggleEvent('beforetoggle', { cancelable: true, oldState: 'closed', newState: 'open' }))) return;
  if (el.hasAttribute('data-w95-po')) return;
  if (popZustand(el) === 'auto') for (const o of POPEN.slice()) if (popZustand(o) === 'auto' && !o.contains(el) && !(quelle && o.contains(quelle))) popVerbergen(o);
  el.setAttribute('data-w95-po', ''); hide(el, '_poQ', quelle || null); POPEN.push(el);
  addT(() => dispatch(el, new ToggleEvent('toggle', { oldState: 'closed', newState: 'open' })), 0, [], 0);
};
const popVerbergen = (el) => {
  if (!el.hasAttribute('data-w95-po')) return;
  dispatch(el, new ToggleEvent('beforetoggle', { oldState: 'open', newState: 'closed' }));
  el.removeAttribute('data-w95-po'); const i = POPEN.indexOf(el); if (i >= 0) POPEN.splice(i, 1);
  addT(() => dispatch(el, new ToggleEvent('toggle', { oldState: 'open', newState: 'closed' })), 0, [], 0);
};
defs(HTMLElement.prototype, {
  get popover() { const z = popZustand(this); return z === 'hint' ? 'hint' : z; }, set popover(v) { if (v === null || v === undefined) this.removeAttribute('popover'); else this.setAttribute('popover', S(v)); },
  showPopover(o) { popPruefen(this, 'showPopover'); if (this.hasAttribute('data-w95-po')) throw dex("Failed to execute 'showPopover' on 'HTMLElement': Invalid on already-showing or disconnected popover elements.", 'InvalidStateError'); popZeigen(this, o && o.source); },
  hidePopover() { popPruefen(this, 'hidePopover'); if (!this.hasAttribute('data-w95-po')) throw dex("Failed to execute 'hidePopover' on 'HTMLElement': Invalid on already-hidden popover elements.", 'InvalidStateError'); popVerbergen(this); },
  togglePopover(o) { popPruefen(this, 'togglePopover'); const offen = this.hasAttribute('data-w95-po'); const force = o === undefined ? undefined : (typeof o === 'object' ? o.force : !!o); if (offen && force !== true) { popVerbergen(this); return false; } if (!offen && force !== false) { popZeigen(this, o && o.source); return true; } return offen; },
});
defs(HTMLElement.prototype, { get popoverTargetElement() { const id = this.getAttribute('popovertarget'); return id ? DOC().getElementById(id) : null; }, set popoverTargetElement(e) { if (e && e.id) this.setAttribute('popovertarget', e.id); else this.removeAttribute('popovertarget'); }, get popoverTargetAction() { return this.getAttribute('popovertargetaction') || 'toggle'; }, set popoverTargetAction(v) { this.setAttribute('popovertargetaction', S(v)); } });

/* ======== Vollbild ======== */
let vollbild = null;
const fsMelden = (el) => addT(() => { dispatch(el, new Event('fullscreenchange', { bubbles: true })); dispatch(DOC(), new Event('fullscreenchange')); }, 0, [], 0);
defs(Element.prototype, {
  requestFullscreen() {
    if (!(D.now() - aktZeit < 5000)) return Promise.reject(new TypeError("Failed to execute 'requestFullscreen' on 'Element': API can only be initiated by a user gesture."));
    if (!this.isConnected) return Promise.reject(new TypeError("Failed to execute 'requestFullscreen' on 'Element': Element is not connected."));
    if (vollbild && vollbild !== this) vollbild.removeAttribute('data-w95-fs'); vollbild = this; this.setAttribute('data-w95-fs', ''); fsMelden(this); return Promise.resolve();
  },
});
defs(Element.prototype, { webkitRequestFullscreen() { return this.requestFullscreen(); }, webkitRequestFullScreen() { return this.requestFullscreen(); } });
const fsAus = () => { const el = vollbild; if (!el) return Promise.reject(new TypeError("Failed to execute 'exitFullscreen' on 'Document': Document not active")); vollbild = null; el.removeAttribute('data-w95-fs'); fsMelden(el); return Promise.resolve(); };
const dd = (k, d) => Object.defineProperty(HTMLDocument.prototype, k, Object.assign({ configurable: true, enumerable: true }, d));
dd('fullscreenElement', { get() { return vollbild; } }); dd('webkitFullscreenElement', { get() { return vollbild; } }); dd('fullscreenEnabled', { get() { return true; } }); dd('webkitFullscreenEnabled', { get() { return true; } });
dd('fullscreen', { get() { return !!vollbild; } }); dd('webkitIsFullScreen', { get() { return !!vollbild; } });
dd('exitFullscreen', { value: fsAus, writable: true }); dd('webkitExitFullscreen', { value: fsAus, writable: true }); dd('webkitCancelFullScreen', { value: fsAus, writable: true });
/* Zeigersperre: gibt es hier nicht, also ehrlich ablehnen */
dd('pointerLockElement', { get() { return null; } });
dd('exitPointerLock', { value() { }, writable: true });
defs(Element.prototype, { requestPointerLock() { addT(() => dispatch(DOC(), new Event('pointerlockerror')), 0, [], 0); return Promise.reject(dex('Pointer lock is not supported.', 'NotSupportedError')); } });
/* Zeiger festhalten: Schnittstelle und Ereignisse; die Zielwahl der Zeigerereignisse folgt weiter der Trefferpruefung */
const PCAP = new WeakMap();
defs(Element.prototype, {
  setPointerCapture(id) { if (!this.isConnected) throw dex("Failed to execute 'setPointerCapture' on 'Element': The element is not connected.", 'InvalidStateError'); let s = PCAP.get(this); if (!s) PCAP.set(this, s = new Set()); if (!s.has(id)) { s.add(id); addT(() => dispatch(this, new Event('gotpointercapture', { bubbles: true })), 0, [], 0); } },
  releasePointerCapture(id) { const s = PCAP.get(this); if (s && s.delete(id)) addT(() => dispatch(this, new Event('lostpointercapture', { bubbles: true })), 0, [], 0); },
  hasPointerCapture(id) { const s = PCAP.get(this); return !!s && s.has(id); },
});

/* ======== Klick und Taste fuer <dialog>, Popover, Vollbild ======== */
G.addEventListener('click', e => {
  const t = e.target; if (!t || t.nodeType !== 1) return;
  const f = t.closest && t.closest('form[method=dialog]');
  if (f && !e.defaultPrevented) { const b = t.closest('button,input[type=submit],input[type=image]'); if (b && f.contains(b) && (b.tagName === 'BUTTON' ? (b.getAttribute('type') || 'submit') === 'submit' : true)) { const d = f.closest('dialog'); if (d) { e.preventDefault(); dlgSchliessen(d, b.getAttribute('value') !== null ? b.getAttribute('value') : undefined); return; } } }
  const inv = t.closest && t.closest('[popovertarget]');
  if (inv && !inv.disabled) { const z = inv.popoverTargetElement; if (z && popZustand(z) !== null) { const a = inv.popoverTargetAction; const offen = z.hasAttribute('data-w95-po'); try { if (a === 'show') { if (!offen) popZeigen(z, inv); } else if (a === 'hide') { if (offen) popVerbergen(z); } else if (offen) popVerbergen(z); else popZeigen(z, inv); } catch (x) { } return; } }
  for (const p of POPEN.slice().reverse()) { if (popZustand(p) !== 'auto') continue; if (p.contains(t) || (p._poQ && p._poQ.contains(t))) break; popVerbergen(p); }
}, false);
G.addEventListener('keydown', e => {
  if (e.key !== 'Escape' || e.defaultPrevented) return;
  if (vollbild) { fsAus(); return; }
  if (MODAL.length) { const d = MODAL[MODAL.length - 1]; if (dispatch(d, new Event('cancel', { cancelable: true }))) dlgSchliessen(d); e.preventDefault(); return; }
  for (const p of POPEN.slice().reverse()) if (popZustand(p) === 'auto') { popVerbergen(p); return; }
}, false);

/* ======== ElementInternals ======== */
class CustomStateSet extends Set { constructor() { ill(); } }
const ARIA = ['ariaAtomic', 'ariaAutoComplete', 'ariaBusy', 'ariaChecked', 'ariaColCount', 'ariaColIndex', 'ariaColSpan', 'ariaCurrent', 'ariaDescription', 'ariaDisabled', 'ariaExpanded', 'ariaHasPopup', 'ariaHidden', 'ariaInvalid', 'ariaKeyShortcuts', 'ariaLabel', 'ariaLevel', 'ariaLive', 'ariaModal', 'ariaMultiLine', 'ariaMultiSelectable', 'ariaOrientation', 'ariaPlaceholder', 'ariaPosInSet', 'ariaPressed', 'ariaReadOnly', 'ariaRelevant', 'ariaRequired', 'ariaRoleDescription', 'ariaRowCount', 'ariaRowIndex', 'ariaRowSpan', 'ariaSelected', 'ariaSetSize', 'ariaSort', 'ariaValueMax', 'ariaValueMin', 'ariaValueNow', 'ariaValueText', 'role'];
class ElementInternals {
  constructor() { ill(); }
  get shadowRoot() { return this._el.shadowRoot || (D.schatten(this._el, 2) || null); }
  get form() { return this._el.closest ? this._el.closest('form') : null; }
  get labels() { const id = this._el.id; return id ? [...D.suche(DOC(), 'label[for="' + id + '"]', 0)] : []; }
  get states() { return this._st; }
  get willValidate() { return !this._v.flags || true; }
  get validity() { const f = this._v; const o = { valueMissing: !!f.valueMissing, typeMismatch: !!f.typeMismatch, patternMismatch: !!f.patternMismatch, tooLong: !!f.tooLong, tooShort: !!f.tooShort, rangeUnderflow: !!f.rangeUnderflow, rangeOverflow: !!f.rangeOverflow, stepMismatch: !!f.stepMismatch, badInput: !!f.badInput, customError: !!f.customError }; o.valid = !Object.values(o).some(Boolean); return o; }
  get validationMessage() { return this._v.msg || ''; }
  get validationTarget() { return this._v.anchor || null; }
  setFormValue(v, s) { this._fv = v; }
  setValidity(fl, msg, anchor) { fl = fl || {}; if (Object.values(fl).some(Boolean) && !msg) throw new TypeError("Failed to execute 'setValidity' on 'ElementInternals': The second argument should not be empty if one or more flags in the first argument are true."); this._v = { ...fl, msg: Object.values(fl).some(Boolean) ? S(msg) : '', anchor }; }
  checkValidity() { const ok = this.validity.valid; if (!ok) dispatch(this._el, new Event('invalid', { cancelable: true })); return ok; }
  reportValidity() { return this.checkValidity(); }
}
for (const k of ARIA) Object.defineProperty(ElementInternals.prototype, k, { get() { return this['_a_' + k] === undefined ? null : this['_a_' + k]; }, set(v) { this['_a_' + k] = v === null || v === undefined ? null : S(v); }, configurable: true, enumerable: true });
exp('ElementInternals', ElementInternals); exp('CustomStateSet', CustomStateSet);
defs(HTMLElement.prototype, {
  attachInternals() {
    if (this._internals) throw dex("Failed to execute 'attachInternals' on 'HTMLElement': ElementInternals for the specified element was already attached.", 'NotSupportedError');
    if (!this.tagName.includes('-')) throw dex("Failed to execute 'attachInternals' on 'HTMLElement': Unable to attach ElementInternals to a customized built-in element.", 'NotSupportedError');
    const i = Object.create(ElementInternals.prototype); hide(i, '_el', this); hide(i, '_v', {}); hide(i, '_st', Object.create(CustomStateSet.prototype)); Object.setPrototypeOf(i._st, CustomStateSet.prototype); hide(i._st, '_s', new Set());
    for (const m of ['add', 'delete', 'has', 'clear', 'forEach', 'values', 'keys', 'entries']) hide(i._st, m, function (...a) { const r = this._s[m](...a); return r === this._s ? this : r; });
    Object.defineProperty(i._st, 'size', { get() { return this._s.size; } }); hide(i._st, Symbol.iterator, function () { return this._s.values(); });
    hide(this, '_internals', i); return i;
  },
});

/* ======== CSS: registerProperty, highlights, Typed OM ======== */
const CSSO = G.CSS;
const regP = new Map();
const props = {
  registerProperty(d) {
    if (!d || typeof d !== 'object') throw new TypeError("Failed to execute 'registerProperty' on 'CSS': The provided value is not of type 'PropertyDefinition'.");
    const n = S(d.name); if (!/^--./.test(n)) throw dex("Failed to execute 'registerProperty' on 'CSS': Invalid property name '" + n + "'.", 'SyntaxError');
    if (d.inherits === undefined) throw new TypeError("Failed to execute 'registerProperty' on 'CSS': required member inherits is undefined.");
    const syn = d.syntax === undefined ? '*' : S(d.syntax); if (syn !== '*' && d.initialValue === undefined) throw dex("Failed to execute 'registerProperty' on 'CSS': An initial value must be provided if the syntax is not '*'.", 'SyntaxError');
    if (regP.has(n)) throw dex("Failed to execute 'registerProperty' on 'CSS': The name provided has already been registered.", 'InvalidModificationError');
    regP.set(n, { name: n, syntax: syn, inherits: !!d.inherits, initialValue: d.initialValue === undefined ? null : S(d.initialValue) });
  },
  registerProperties() { },
};
for (const [k, v] of Object.entries(props)) Object.defineProperty(CSSO, k, { value: v, writable: true, configurable: true, enumerable: true });
class Highlight { constructor(...r) { hide(this, '_s', new Set(r)); this.priority = 0; this.type = 'highlight'; } get size() { return this._s.size; } add(r) { this._s.add(r); return this; } delete(r) { return this._s.delete(r); } has(r) { return this._s.has(r); } clear() { this._s.clear(); } forEach(f, t) { this._s.forEach(v => f.call(t, v, v, this)); } values() { return this._s.values(); } keys() { return this._s.values(); } entries() { return this._s.entries(); } [Symbol.iterator]() { return this._s.values(); } }
const HTOK = {};
class HighlightRegistry extends Map { constructor(t) { if (t !== HTOK) ill(); super(); } set(k, v) { if (!(v instanceof Highlight)) throw new TypeError("Failed to execute 'set' on 'HighlightRegistry': parameter 2 is not of type 'Highlight'."); return super.set(k, v); } }
Object.defineProperty(CSSO, 'highlights', { value: new HighlightRegistry(HTOK), configurable: true, enumerable: true });
exp('Highlight', Highlight); exp('HighlightRegistry', HighlightRegistry);
/* Typed OM */
class CSSStyleValue { constructor() { ill(); } static parse(p, v) { return new CSSUnparsedValue_([S(v)]); } static parseAll(p, v) { return [CSSStyleValue.parse(p, v)]; } toString() { return ''; } }
const UNITS = ['number', 'percent', 'em', 'rem', 'ex', 'ch', 'lh', 'vw', 'vh', 'vmin', 'vmax', 'cm', 'mm', 'in', 'pt', 'pc', 'px', 'Q', 'deg', 'grad', 'rad', 'turn', 's', 'ms', 'Hz', 'kHz', 'dpi', 'dpcm', 'dppx', 'fr', 'cqw', 'cqh', 'svh', 'dvh', 'lvh', 'svw', 'dvw', 'lvw'];
class CSSNumericValue extends CSSStyleValue { constructor() { super(); } }
class CSSUnitValue extends CSSNumericValue {
  constructor(v, u) { if (arguments.length < 2) throw new TypeError("Failed to construct 'CSSUnitValue': 2 arguments required, but only " + arguments.length + ' present.'); if (!UNITS.includes(u)) throw new TypeError("Failed to construct 'CSSUnitValue': Invalid unit: " + u); const o = Object.create(CSSUnitValue.prototype); frei(o, 'value', +v); frei(o, 'unit', u); return o; }
  toString() { return this.unit === 'number' ? S(this.value) : this.unit === 'percent' ? this.value + '%' : this.value + this.unit; }
  to(u) { if (u === this.unit) return this; const px = { px: 1, cm: 96 / 2.54, mm: 96 / 25.4, in: 96, pt: 96 / 72, pc: 16, Q: 96 / 101.6 }; if (px[u] && px[this.unit]) return new CSSUnitValue(this.value * px[this.unit] / px[u], u); throw new TypeError("Failed to execute 'to' on 'CSSNumericValue': Cannot convert '" + this.unit + "' to '" + u + "'."); }
  add(o) { if (o.unit !== this.unit) throw new TypeError('Incompatible units'); return new CSSUnitValue(this.value + o.value, this.unit); }
  sub(o) { if (o.unit !== this.unit) throw new TypeError('Incompatible units'); return new CSSUnitValue(this.value - o.value, this.unit); }
  mul(n) { return new CSSUnitValue(this.value * +n, this.unit); } div(n) { return new CSSUnitValue(this.value / +n, this.unit); }
  equals(o) { return o instanceof CSSUnitValue && o.unit === this.unit && o.value === this.value; }
  get type() { return {}; }
}
class CSSKeywordValue extends CSSStyleValue { constructor(v) { const o = Object.create(CSSKeywordValue.prototype); if (v === '') throw new TypeError("Failed to construct 'CSSKeywordValue': Keyword cannot be empty."); frei(o, 'value', S(v)); return o; } toString() { return this.value; } }
class CSSUnparsedValue_ extends CSSStyleValue { constructor(a) { const o = Object.create(CSSUnparsedValue_.prototype); frei(o, 'length', a.length); a.forEach((x, i) => frei(o, i, x)); return o; } toString() { let s = ''; for (let i = 0; i < this.length; i++) s += this[i]; return s; } }
class CSSMathValue extends CSSNumericValue { constructor() { ill(); } }
class CSSTransformValue extends CSSStyleValue { constructor(l) { const o = Object.create(CSSTransformValue.prototype); frei(o, 'length', l.length); frei(o, 'is2D', true); [...l].forEach((x, i) => frei(o, i, x)); return o; } toString() { let s = []; for (let i = 0; i < this.length; i++) s.push(this[i].toString()); return s.join(' '); } }
for (const [k, v] of Object.entries({ CSSStyleValue, CSSNumericValue, CSSUnitValue, CSSKeywordValue, CSSUnparsedValue: CSSUnparsedValue_, CSSMathValue, CSSTransformValue })) exp(k, v);
for (const u of UNITS) if (!(u in CSSO)) Object.defineProperty(CSSO, u, { value: v => new CSSUnitValue(v, u), writable: true, configurable: true, enumerable: true });
const typWert = (v) => { v = S(v).trim(); let m = /^(-?(?:\d+\.?\d*|\.\d+)(?:e[+-]?\d+)?)([a-zA-Z%]*)$/.exec(v); if (m) { const u = m[2] === '%' ? 'percent' : m[2] === '' ? 'number' : m[2]; if (UNITS.includes(u)) return new CSSUnitValue(+m[1], u); } if (/^[a-zA-Z-]+$/.test(v)) return new CSSKeywordValue(v); return new CSSUnparsedValue_([v]); };
class StylePropertyMapReadOnly {
  constructor() { ill(); }
  get size() { return this._namen().length; }
  _namen() { return this._lesen().map(x => x[0]); }
  get(p) { const v = this._wert(S(p).toLowerCase()); return v === '' || v === undefined || v === null ? undefined : typWert(v); }
  getAll(p) { const v = this.get(p); return v === undefined ? [] : [v]; }
  has(p) { return this.get(p) !== undefined; }
  forEach(f, t) { for (const [k, v] of this._lesen()) f.call(t, [typWert(v)], k, this); }
  entries() { return this._lesen().map(([k, v]) => [k, [typWert(v)]])[Symbol.iterator](); } keys() { return this._namen()[Symbol.iterator](); } values() { return this._lesen().map(([, v]) => [typWert(v)])[Symbol.iterator](); } [Symbol.iterator]() { return this.entries(); }
}
class StylePropertyMap extends StylePropertyMapReadOnly {
  set(p, ...v) { this._el.style.setProperty(S(p), v.map(x => S(x)).join(' ')); }
  append(p, ...v) { const a = this._el.style.getPropertyValue(S(p)); this._el.style.setProperty(S(p), (a ? a + ' ' : '') + v.map(x => S(x)).join(' ')); }
  delete(p) { this._el.style.removeProperty(S(p)); } clear() { this._el.style.cssText = ''; }
}
const mkMap = (el, K, lesen, wert) => { const m = Object.create(K.prototype); hide(m, '_el', el); hide(m, '_lesen', lesen); hide(m, '_wert', wert); return m; };
defs(HTMLElement.prototype, {
  get attributeStyleMap() { if (!this._asm) hide(this, '_asm', mkMap(this, StylePropertyMap, () => { const st = this.style; const o = []; for (let i = 0; i < st.length; i++) { const k = st[i]; o.push([k, st.getPropertyValue(k)]); } return o; }, k => this.style.getPropertyValue(k))); return this._asm; },
  computedStyleMap() { return mkMap(this, StylePropertyMapReadOnly, () => { const cs = G.getComputedStyle(this); const o = []; for (let i = 0; i < cs.length; i++) { const k = cs[i]; o.push([k, cs.getPropertyValue(k)]); } return o; }, k => G.getComputedStyle(this).getPropertyValue(k)); },
});
exp('StylePropertyMapReadOnly', StylePropertyMapReadOnly); exp('StylePropertyMap', StylePropertyMap);
}
