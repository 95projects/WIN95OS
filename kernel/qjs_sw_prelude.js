// SPDX-License-Identifier: MPL-2.0
// Copyright (c) 2026 Quadrat
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
(function (D, G) {
'use strict';
/*
 * JavaScript-Vorspann der Service Worker (ServiceWorkerGlobalScope). Die Abschnitte zwischen den Markierungen sind aus dem Vorspann der Seite
 * uebernommen (tools/mkworker.py): Ereignisse, Zeitgeber, URL, Kodierung, Blob/Headers/Request/Response, Streams. Dazu kommt, was nur im Worker gilt:
 * Ereignisse install/activate/fetch/message, registration, clients, skipWaiting, caches (Cache API), importScripts (aus vorab geladenen Quellen), fetch ueber das Netz (C: D.net).
 * NICHT vorhanden: DOM, XMLHttpRequest, WebSocket/EventSource, localStorage, IndexedDB, WebAssembly, Push, Background Sync.
 */
const S = String;
const exp = (k, v) => Object.defineProperty(G, k, { value: v, writable: true, configurable: true, enumerable: false });
const hide = (o, k, v) => Object.defineProperty(o, k, { value: v, writable: true, configurable: true, enumerable: false });
const defs = (proto, src) => { for (const k of Reflect.ownKeys(src)) { const d = Object.getOwnPropertyDescriptor(src, k); d.enumerable = false; d.configurable = true; Object.defineProperty(proto, k, d); } };
const istKnoten = () => false; let SH_AKTIV = false; const eventPfad = () => []; const retarget = t => t;
const weiter = x => (x == null ? '' : S(x));
const WAM = new Map(); const illegal = () => { throw new TypeError('Illegal constructor'); };
const INFO = D.winfo();   /* [Adresse des Worker-Skripts, Name, Art] */

/* ───────── Fehler, Konsole ───────── */
function describe(e) {
  try {
    if (e instanceof Error) {
      const fr = typeof e.stack === 'string' ? e.stack.split('\n').map(l => l.trim()).filter(l => l.startsWith('at ')) : [];
      /* erste Zeile voll, weitere kurz ("Name@Zeile:Spalte"), damit man im Protokoll sieht, WER den Fehler ausgeloest hat */
      const kurz = l => { const m = /^at (\S+) \(.*?:(\d+:\d+)\)$/.exec(l) || /^at .*?:(\d+:\d+)$/.exec(l); return m ? (m.length > 2 ? m[1] + '@' + m[2] : '@' + m[1]) : l.slice(3, 40); };
      return S(e) + (fr.length ? '   ' + fr[0] + (fr.length > 1 ? '   <- ' + fr.slice(1, 20).map(kurz).join(' <- ') : '') : '');
    }
    return 'Ausnahme: ' + S(e);
  } catch (x) { return 'Ausnahme'; }
}
let inReport = false;
function report(e) {
  if (inReport) { D.fehler(describe(e)); return; }
  inReport = true;
  try { const ev = new ErrorEvent('error', { message: describe(e), error: e, cancelable: true }); if (dispatch(G, ev)) D.fehler(describe(e)); } catch (x) { D.fehler(describe(e)); }
  inReport = false;
}
const show = v => {
  if (typeof v === 'string') return v;
  if (v instanceof Error) return describe(v);
  if (typeof v === 'function') return S(v).split('\n')[0];
  if (typeof v === 'symbol') return v.toString();
  if (v && typeof v === 'object') { try { const s = JSON.stringify(v); if (s !== undefined) return s; } catch (x) { } }
  return S(v);
};
const logger = p => (...a) => D.msg(p + a.map(show).join(' '));
const counts = new Map(), timers_ = new Map();
exp('console', {
  log: logger(''), info: logger(''), debug: logger(''), trace: logger(''), dir: logger(''), table: logger(''), group: logger(''), groupCollapsed: logger(''),
  warn: logger('Warnung: '), error: logger('Fehler: '),
  groupEnd() { }, clear() { },
  assert(c, ...a) { if (!c) D.msg('Assertion fehlgeschlagen: ' + a.map(show).join(' ')); },
  count(l = 'default') { const n = (counts.get(l) || 0) + 1; counts.set(l, n); D.msg(l + ': ' + n); },
  time(l = 'default') { timers_.set(l, D.now()); },
  timeEnd(l = 'default') { if (timers_.has(l)) { D.msg(l + ': ' + (D.now() - timers_.get(l)) + ' ms'); timers_.delete(l); } },
});

/* ───────── Zeitgeber ───────── */
let tid = 0; const T = [];
function neuberechnen() { let nx = Infinity; for (const x of T) if (x.t < nx) nx = x.t; D.setnext(nx === Infinity ? -1 : nx); }
function addT(fn, ms, args, iv) {
  if (typeof fn !== 'function') { const code = S(fn); fn = () => (0, eval)(code); }
  ms = +ms; if (!(ms > 0)) ms = 0;
  const id = ++tid; T.push({ id, t: D.now() + ms, fn, args, iv: iv ? Math.max(ms, 10) : 0 }); neuberechnen(); return id;
}
const clr = id => { const i = T.findIndex(x => x.id === id); if (i >= 0) T.splice(i, 1); neuberechnen(); };
exp('setTimeout', (f, ms, ...a) => addT(f, ms, a, 0));
exp('setInterval', (f, ms, ...a) => addT(f, ms, a, 1));
exp('setImmediate', (f, ...a) => addT(f, 0, a, 0));
exp('clearTimeout', clr); exp('clearInterval', clr); exp('clearImmediate', clr);
exp('requestAnimationFrame', f => addT(t => f(D.now()), 16, [], 0));
exp('cancelAnimationFrame', clr);
exp('requestIdleCallback', f => addT(() => f({ didTimeout: false, timeRemaining: () => 10 }), 1, [], 0));
exp('cancelIdleCallback', clr);
exp('queueMicrotask', f => { Promise.resolve().then(() => { try { f(); } catch (e) { report(e); } }); });
exp('__tick', function (now) {
  let ran = 0;
  for (let guard = 0; guard < 500; guard++) {
    let b = -1;
    for (let i = 0; i < T.length; i++) if (T[i].t <= now && (b < 0 || T[i].t < T[b].t)) b = i;
    if (b < 0) break;
    const x = T[b];
    if (x.iv) x.t = Math.max(x.t + x.iv, now + 1); else T.splice(b, 1);
    try { x.fn.apply(G, x.args); } catch (e) { report(e); }
    ran = 1;
  }
  neuberechnen(); return ran;
});

/* ───────── Ereignisse ───────── */
const STOP = new WeakMap();
class Event {
  constructor(type, o) {
    o = o || {};
    hide(this, 'type', S(type)); hide(this, 'bubbles', !!o.bubbles); hide(this, 'cancelable', !!o.cancelable); hide(this, 'composed', !!o.composed);
    hide(this, 'defaultPrevented', false); hide(this, 'target', null); hide(this, 'currentTarget', null); hide(this, 'srcElement', null);
    hide(this, 'eventPhase', 0); hide(this, 'timeStamp', D.now()); hide(this, 'isTrusted', false);
  }
  preventDefault() { if (this.cancelable) hide(this, 'defaultPrevented', true); }
  stopPropagation() { if (!STOP.get(this)) STOP.set(this, 1); }
  stopImmediatePropagation() { STOP.set(this, 2); }
  composedPath() { return this._pfad ? this._pfad.slice() : []; }
  initEvent(t, b, c) { hide(this, 'type', S(t)); hide(this, 'bubbles', !!b); hide(this, 'cancelable', !!c); }
  get returnValue() { return !this.defaultPrevented; }
  set returnValue(v) { if (!v) this.preventDefault(); }
  get cancelBubble() { return !!STOP.get(this); }
  set cancelBubble(v) { if (v) this.stopPropagation(); }
}
Event.NONE = 0; Event.CAPTURING_PHASE = 1; Event.AT_TARGET = 2; Event.BUBBLING_PHASE = 3;
const initFelder = (ev, o, felder) => { o = o || {}; for (const k of Object.keys(felder)) hide(ev, k, k in o ? o[k] : felder[k]); };
class CustomEvent extends Event { constructor(t, o) { super(t, o); initFelder(this, o, { detail: null }); } initCustomEvent(t, b, c, d) { this.initEvent(t, b, c); hide(this, 'detail', d === undefined ? null : d); } }
class UIEvent extends Event { constructor(t, o) { super(t, o); initFelder(this, o, { detail: 0, view: null }); } }
class MouseEvent extends UIEvent { constructor(t, o) { super(t, o); initFelder(this, o, { clientX: 0, clientY: 0, screenX: 0, screenY: 0, pageX: 0, pageY: 0, offsetX: 0, offsetY: 0, button: 0, buttons: 0, ctrlKey: false, shiftKey: false, altKey: false, metaKey: false, relatedTarget: null }); } }
class KeyboardEvent extends UIEvent { constructor(t, o) { super(t, o); initFelder(this, o, { key: '', code: '', keyCode: 0, which: 0, charCode: 0, repeat: false, ctrlKey: false, shiftKey: false, altKey: false, metaKey: false }); } }
class FocusEvent extends UIEvent { constructor(t, o) { super(t, o); initFelder(this, o, { relatedTarget: null }); } }
class InputEvent extends UIEvent { constructor(t, o) { super(t, o); initFelder(this, o, { data: null, inputType: 'insertText', isComposing: false }); } }
class MessageEvent extends Event { constructor(t, o) { super(t, o); initFelder(this, o, { data: null, origin: '', lastEventId: '', source: null, ports: [] }); } }
class ErrorEvent extends Event { constructor(t, o) { super(t, o); initFelder(this, o, { message: '', filename: '', lineno: 0, colno: 0, error: null }); } }
class HashChangeEvent extends Event { constructor(t, o) { super(t, o); initFelder(this, o, { oldURL: '', newURL: '' }); } }
class PopStateEvent extends Event { constructor(t, o) { super(t, o); initFelder(this, o, { state: null }); } }
class WheelEvent extends MouseEvent { constructor(t, o) { super(t, o); initFelder(this, o, { deltaX: 0, deltaY: 0, deltaZ: 0, deltaMode: 0 }); } }
class PointerEvent extends MouseEvent { constructor(t, o) { super(t, o); initFelder(this, o, { pointerId: 0, width: 1, height: 1, pressure: 0, tangentialPressure: 0, tiltX: 0, tiltY: 0, twist: 0, pointerType: '', isPrimary: false }); } }
class TouchEvent extends UIEvent { constructor(t, o) { super(t, o); initFelder(this, o, { touches: [], targetTouches: [], changedTouches: [], ctrlKey: false, shiftKey: false, altKey: false, metaKey: false }); } }
class DragEvent extends MouseEvent { constructor(t, o) { super(t, o); initFelder(this, o, { dataTransfer: null }); } }
class ClipboardEvent extends Event { constructor(t, o) { super(t, o); initFelder(this, o, { clipboardData: null }); } }
class AnimationEvent extends Event { constructor(t, o) { super(t, o); initFelder(this, o, { animationName: '', elapsedTime: 0, pseudoElement: '' }); } }
class TransitionEvent extends Event { constructor(t, o) { super(t, o); initFelder(this, o, { propertyName: '', elapsedTime: 0, pseudoElement: '' }); } }
class CompositionEvent extends UIEvent { constructor(t, o) { super(t, o); initFelder(this, o, { data: '' }); } }
class StorageEvent extends Event { constructor(t, o) { super(t, o); initFelder(this, o, { key: null, oldValue: null, newValue: null, url: '', storageArea: null }); } }
class PageTransitionEvent extends Event { constructor(t, o) { super(t, o); initFelder(this, o, { persisted: false }); } }
class SubmitEvent extends Event { constructor(t, o) { super(t, o); initFelder(this, o, { submitter: null }); } }
class PromiseRejectionEvent extends Event { constructor(t, o) { super(t, o); initFelder(this, o, { promise: null, reason: undefined }); } }
class BeforeUnloadEvent extends Event { constructor(t, o) { super(t, o); } }
for (const [k, v] of Object.entries({ Event, CustomEvent, UIEvent, MouseEvent, KeyboardEvent, FocusEvent, InputEvent, MessageEvent, ErrorEvent, HashChangeEvent, PopStateEvent, WheelEvent, PointerEvent, TouchEvent, DragEvent, ClipboardEvent, AnimationEvent, TransitionEvent, CompositionEvent, StorageEvent, PageTransitionEvent, SubmitEvent, PromiseRejectionEvent, BeforeUnloadEvent })) exp(k, v);

const LS = new WeakMap();   /* Ziel -> Liste { type, fn, capture, once } */
class EventTarget {
  constructor() { }
  addEventListener(type, fn, opt) {
    if (fn == null) return;
    const capture = typeof opt === 'boolean' ? opt : !!(opt && opt.capture), once = !!(opt && typeof opt === 'object' && opt.once);
    type = S(type); let l = LS.get(this); if (!l) LS.set(this, l = []);
    if (l.some(e => e.type === type && e.fn === fn && e.capture === capture)) return;
    l.push({ type, fn, capture, once });
  }
  removeEventListener(type, fn, opt) {
    const capture = typeof opt === 'boolean' ? opt : !!(opt && opt.capture), l = LS.get(this); if (!l) return;
    const i = l.findIndex(e => e.type === S(type) && e.fn === fn && e.capture === capture); if (i >= 0) l.splice(i, 1);
  }
  dispatchEvent(ev) {
    if (!(ev instanceof Event)) throw new TypeError('Parameter 1 ist kein Event');
    return dispatch(this, ev);
  }
}
exp('EventTarget', EventTarget);

const OP = new WeakMap();   /* Ziel -> { typ: Funktion } fuer onclick = ... */
const AF = new WeakMap();   /* Element -> { typ: { code, fn } } fuer on...-Attribute */
function attrFn(n, type) {
  if (!n || typeof n.getAttribute !== 'function') return null;
  const code = n.getAttribute('on' + type); if (code == null) return null;
  let m = AF.get(n); if (!m) AF.set(n, m = {});
  const c = m[type]; if (c && c.code === code) return c.fn;
  let fn = null; try { fn = new Function('event', code); } catch (e) { report(e); }
  m[type] = { code, fn }; return fn;
}
function aufruf(fn, self, ev, prop) {
  try {
    const r = typeof fn === 'function' ? fn.call(self, ev) : fn.handleEvent(ev);
    if (prop && r === false) ev.preventDefault();
  } catch (e) { report(e); }
}
function laufen(n, ev, cap) {
  hide(ev, 'currentTarget', n);
  if (dispTarget) { const rt = retarget(dispTarget, n); if (rt !== ev.target) { hide(ev, 'target', rt); hide(ev, 'srcElement', rt); } }
  if (cap !== true) {
    const op = OP.get(n); const h = (op && op[ev.type]) || attrFn(n, ev.type);
    if (typeof h === 'function') aufruf(h, n, ev, true);
  }
  const l = LS.get(n);
  if (l) for (const e of l.slice()) {
    if (e.type !== ev.type || (cap !== null && e.capture !== cap)) continue;
    if (e.once) { const i = l.indexOf(e); if (i >= 0) l.splice(i, 1); }
    aufruf(e.fn, n, ev, false);
    if (STOP.get(ev) === 2) break;
  }
}
let dispTarget = null;
function dispatch(target, ev) {
  const path = [];
  if (SH_AKTIV && (typeof target === 'object') && target !== G && istKnoten(target)) { for (const n of eventPfad(target, ev.composed)) path.push(n); }
  else for (let n = target; n; n = n.parentNode) path.push(n);
  if (target !== G && path[path.length - 1] === G.document) path.push(G);
  const dtAlt = dispTarget; dispTarget = SH_AKTIV ? target : null;
  hide(ev, '_pfad', path.slice());
  try { return dispatchLauf(target, ev, path); } finally { dispTarget = dtAlt; }
}
function dispatchLauf(target, ev, path) {
  hide(ev, 'target', target); hide(ev, 'srcElement', target); STOP.delete(ev);
  for (let i = path.length - 1; i > 0 && !STOP.get(ev); i--) { hide(ev, 'eventPhase', 1); laufen(path[i], ev, true); }
  if (!STOP.get(ev)) { hide(ev, 'eventPhase', 2); laufen(target, ev, null); }
  if (ev.bubbles) for (let i = 1; i < path.length && !STOP.get(ev); i++) { hide(ev, 'eventPhase', 3); laufen(path[i], ev, false); }
  hide(ev, 'eventPhase', 0); hide(ev, 'currentTarget', null);
  return !ev.defaultPrevented;
}
for (const t of ['click', 'dblclick', 'mousedown', 'mouseup', 'mouseover', 'mouseout', 'mousemove', 'mouseenter', 'mouseleave', 'contextmenu', 'wheel', 'keydown', 'keyup', 'keypress',
  'input', 'change', 'submit', 'reset', 'focus', 'blur', 'focusin', 'focusout', 'load', 'unload', 'beforeunload', 'error', 'abort', 'resize', 'scroll', 'select', 'invalid',
  'hashchange', 'popstate', 'message', 'storage', 'readystatechange', 'DOMContentLoaded', 'touchstart', 'touchend', 'touchmove', 'dragstart', 'dragend', 'drop', 'copy', 'paste', 'cut', 'online', 'offline', 'visibilitychange', 'pageshow', 'pagehide', 'loadstart', 'loadend', 'progress', 'timeout', 'open', 'close', 'transitionrun', 'transitionstart', 'transitionend', 'transitioncancel', 'animationstart', 'animationiteration', 'animationend', 'animationcancel'])
  Object.defineProperty(EventTarget.prototype, 'on' + t, {
    configurable: true, enumerable: false,
    get() { const o = OP.get(this); const h = o && o[t]; return h === undefined ? attrFn(this, t) : h; },
    set(f) { let o = OP.get(this); if (!o) OP.set(this, o = Object.create(null)); o[t] = typeof f === 'function' ? f : null; },
  });
const NICHT_BLASEN = new Set(['focus', 'blur', 'load', 'unload', 'mouseenter', 'mouseleave', 'error', 'abort', 'scroll']);
const NICHT_ABBRECHBAR = new Set(['input', 'change', 'load', 'unload', 'focus', 'blur', 'focusin', 'focusout', 'error', 'scroll', 'resize', 'DOMContentLoaded', 'mouseenter', 'mouseleave']);
function keyName(t) {
  if (t === 10 || t === 13) return 'Enter'; if (t === 8) return 'Backspace'; if (t === 9) return 'Tab'; if (t === 27) return 'Escape'; if (t === 127) return 'Delete';
  if (t >= 32 && t < 0x110000) return String.fromCodePoint(t); return 'Unidentified';
}
function neuesEreignis(typ, taste) {
  const o = { bubbles: !NICHT_BLASEN.has(typ), cancelable: !NICHT_ABBRECHBAR.has(typ) };
  if (typ.startsWith('key')) {
    const k = keyName(taste); const kc = (taste === 10 ? 13 : taste >= 97 && taste <= 122 ? taste - 32 : taste);
    return new KeyboardEvent(typ, { ...o, key: k, code: k.length === 1 ? (/[a-z]/i.test(k) ? 'Key' + k.toUpperCase() : /\d/.test(k) ? 'Digit' + k : '') : k, keyCode: kc, which: kc, charCode: typ === 'keypress' ? taste : 0, shiftKey: k.length === 1 && k !== k.toLowerCase() });
  }
  if (typ === 'click' || typ === 'dblclick' || typ.startsWith('mouse') || typ === 'contextmenu') return new MouseEvent(typ, o);
  if (typ === 'input') return new InputEvent(typ, o);
  if (typ === 'focus' || typ === 'blur' || typ === 'focusin' || typ === 'focusout') return new FocusEvent(typ, o);
  return new Event(typ, o);
}
exp('__fire', function (node, typ, taste) { const ev = neuesEreignis(typ, taste | 0); ev && hide(ev, 'isTrusted', true); ev && hide(ev, 'composed', true); return dispatch(node, ev) ? 0 : 1; });
const fire = (n, typ) => dispatch(n, neuesEreignis(typ, 0));
let fAlt = null, fWert = '';
exp('__fokus', function (f) {
  if (f === fAlt) return;
  const alt = fAlt; fAlt = f;
  if (alt) { const v = D.wert(alt); if (v !== null && v !== undefined && v !== fWert && D.istfeld(alt) && !D.haken(alt)) fire(alt, 'change'); fire(alt, 'blur'); }
  if (f) { const v = D.wert(f); fWert = v == null ? '' : v; fire(f, 'focus'); }
});
exp('__feld', function (f) { fire(f, 'input'); fire(f, 'change'); });
exp('__anim', function (node, typ, name, ms) {
  if (typ === 'waend' || typ === 'wacancel') { const a = WAM.get(+name.slice(2)); if (a && typ === 'waend') a._fertig(); return; }
  const o = { bubbles: true, elapsedTime: ms / 1000 };
  const ev = typ.startsWith('transition') ? new TransitionEvent(typ, Object.assign(o, { propertyName: name })) : new AnimationEvent(typ, Object.assign(o, { animationName: name }));
  dispatch(node, ev);
});

/* ───────── URL ───────── */
function pfadNormal(p) {
  const out = [];
  for (const s of p.split('/')) { if (s === '..') { if (out.length > 1) out.pop(); } else if (s !== '.') out.push(s); }
  let r = out.join('/'); if (p.endsWith('/..') || p.endsWith('/.')) r += '/'; return r;
}
const PORTS = { 'http:': '80', 'https:': '443', 'ftp:': '21' };
class URLSearchParams {
  #l = []; #u = null;
  constructor(init) {
    if (typeof init === 'string') { this.#parse(init); }
    else if (init && typeof init[Symbol.iterator] === 'function') { for (const [k, v] of init) this.#l.push([S(k), S(v)]); }
    else if (init && typeof init === 'object') { for (const k of Object.keys(init)) this.#l.push([k, S(init[k])]); }
  }
  #parse(s) { this.#l = []; if (s[0] === '?') s = s.slice(1); for (const p of s.split('&')) { if (!p) continue; const i = p.indexOf('='); const d = x => { try { return decodeURIComponent(x.replace(/\+/g, ' ')); } catch (e) { return x; } }; this.#l.push(i < 0 ? [d(p), ''] : [d(p.slice(0, i)), d(p.slice(i + 1))]); } }
  _bind(u, s) { this.#u = u; this.#parse(s); }
  #sync() { if (this.#u) this.#u._suche(this.toString()); }
  append(k, v) { this.#l.push([S(k), S(v)]); this.#sync(); }
  delete(k) { this.#l = this.#l.filter(e => e[0] !== S(k)); this.#sync(); }
  get(k) { const e = this.#l.find(e => e[0] === S(k)); return e ? e[1] : null; }
  getAll(k) { return this.#l.filter(e => e[0] === S(k)).map(e => e[1]); }
  has(k) { return this.#l.some(e => e[0] === S(k)); }
  set(k, v) { k = S(k); const i = this.#l.findIndex(e => e[0] === k); if (i < 0) this.#l.push([k, S(v)]); else { this.#l[i][1] = S(v); this.#l = this.#l.filter((e, j) => j <= i || e[0] !== k); } this.#sync(); }
  sort() { this.#l.sort((a, b) => a[0] < b[0] ? -1 : a[0] > b[0] ? 1 : 0); this.#sync(); }
  forEach(f, t) { for (const [k, v] of this.#l) f.call(t, v, k, this); }
  *entries() { for (const e of this.#l) yield [e[0], e[1]]; }
  *keys() { for (const e of this.#l) yield e[0]; }
  *values() { for (const e of this.#l) yield e[1]; }
  [Symbol.iterator]() { return this.entries(); }
  get size() { return this.#l.length; }
  toString() { const q = x => encodeURIComponent(x).replace(/%20/g, '+').replace(/[!'()~]/g, c => '%' + c.charCodeAt(0).toString(16).toUpperCase()); return this.#l.map(e => q(e[0]) + '=' + q(e[1])).join('&'); }
}
class URL {
  #p = {}; #sp;
  constructor(u, base) {
    u = S(u).trim();
    let m = /^([a-zA-Z][a-zA-Z0-9+.-]*:)(.*)$/.exec(u);
    if (!m) {
      if (base === undefined) throw new TypeError('Ungueltige URL: ' + u);
      const b = base instanceof URL ? base : new URL(base);
      if (u.startsWith('//')) return new URL(b.protocol + u);
      let pfad, such = '', hash = '';
      let r = u; const hi = r.indexOf('#'); if (hi >= 0) { hash = r.slice(hi); r = r.slice(0, hi); }
      const qi = r.indexOf('?'); if (qi >= 0) { such = r.slice(qi); r = r.slice(0, qi); }
      if (r === '') { pfad = b.pathname; if (qi < 0) such = b.search; }
      else if (r[0] === '/') pfad = r;
      else pfad = b.pathname.slice(0, b.pathname.lastIndexOf('/') + 1) + r;
      return new URL(b.protocol + (b.#p.slashes ? '//' + (b.#p.auth || '') + b.host : '') + pfad.replace(/^(?!\/)/, '/') + such + hash);
    }
    const p = this.#p; p.protocol = m[1].toLowerCase(); let rest = m[2];
    const hi = rest.indexOf('#'); p.hash = hi >= 0 ? rest.slice(hi) : ''; if (hi >= 0) rest = rest.slice(0, hi);
    const qi = rest.indexOf('?'); p.search = qi >= 0 ? rest.slice(qi) : ''; if (qi >= 0) rest = rest.slice(0, qi);
    if (p.hash === '#') p.hash = ''; if (p.search === '?') p.search = '';
    p.slashes = rest.startsWith('//');
    if (p.slashes) {
      rest = rest.slice(2); const si = rest.indexOf('/'); let auth = si >= 0 ? rest.slice(0, si) : rest; rest = si >= 0 ? rest.slice(si) : '';
      const at = auth.lastIndexOf('@'); if (at >= 0) { p.auth = auth.slice(0, at + 1); auth = auth.slice(at + 1); } else p.auth = undefined;
      const ci = auth.lastIndexOf(':'); if (ci >= 0 && !auth.endsWith(']')) { p.hostname = auth.slice(0, ci).toLowerCase(); p.port = auth.slice(ci + 1); } else { p.hostname = auth.toLowerCase(); p.port = ''; }
      if (p.port === PORTS[p.protocol]) p.port = '';
      if (p.protocol !== 'file:' && !p.hostname) throw new TypeError('Ungueltige URL: ' + u);
      p.pathname = pfadNormal(rest || '/');
    } else { p.hostname = ''; p.port = ''; p.pathname = rest; }
    this.#sp = new URLSearchParams(); this.#sp._bind(this, p.search);
  }
  _suche(s) { this.#p.search = s ? '?' + s : ''; }
  get protocol() { return this.#p.protocol; } set protocol(v) { this.#p.protocol = S(v).replace(/:?$/, ':'); }
  get hostname() { return this.#p.hostname; } set hostname(v) { this.#p.hostname = S(v); }
  get port() { return this.#p.port; } set port(v) { this.#p.port = S(v); }
  get host() { return this.#p.hostname + (this.#p.port ? ':' + this.#p.port : ''); }
  set host(v) { v = S(v); const i = v.lastIndexOf(':'); if (i >= 0) { this.#p.hostname = v.slice(0, i); this.#p.port = v.slice(i + 1); } else { this.#p.hostname = v; this.#p.port = ''; } }
  get pathname() { return this.#p.pathname; } set pathname(v) { v = S(v); this.#p.pathname = v[0] === '/' ? v : '/' + v; }
  get search() { return this.#p.search; } set search(v) { v = S(v); this.#p.search = v && v !== '?' ? (v[0] === '?' ? v : '?' + v) : ''; this.#sp._bind(this, this.#p.search); }
  get hash() { return this.#p.hash; } set hash(v) { v = S(v); this.#p.hash = v && v !== '#' ? (v[0] === '#' ? v : '#' + v) : ''; }
  get origin() { return this.#p.slashes && this.#p.protocol !== 'file:' ? this.#p.protocol + '//' + this.host : 'null'; }
  get username() { return this.#p.auth ? this.#p.auth.slice(0, -1).split(':')[0] : ''; }
  get password() { return this.#p.auth ? this.#p.auth.slice(0, -1).split(':').slice(1).join(':') : ''; }
  get searchParams() { return this.#sp; }
  get href() { const p = this.#p; return p.protocol + (p.slashes ? '//' + (p.auth || '') + this.host : '') + p.pathname + p.search + p.hash; }
  set href(v) { const n = new URL(v); this.#p = n.#p; this.#sp = n.#sp; this.#sp._bind(this, this.#p.search); }
  toString() { return this.href; } toJSON() { return this.href; }
  static canParse(u, b) { try { new URL(u, b); return true; } catch (e) { return false; } }
}
exp('URL', URL); exp('URLSearchParams', URLSearchParams);
const aufloesen = rel => { try { return new URL(S(rel), G.location.href).href; } catch (e) { return S(rel); } };


/* Kodierung */
const B64 = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
exp('btoa', s => {
  s = S(s); let o = '';
  for (let i = 0; i < s.length; i += 3) {
    const a = s.charCodeAt(i), b = s.charCodeAt(i + 1), c = s.charCodeAt(i + 2);
    if (a > 255 || b > 255 || c > 255) throw new Error('Zeichenfolge enthaelt Zeichen ausserhalb von Latin1');
    o += B64[a >> 2] + B64[((a & 3) << 4) | ((b || 0) >> 4)] + (i + 1 < s.length ? B64[((b & 15) << 2) | ((c || 0) >> 6)] : '=') + (i + 2 < s.length ? B64[c & 63] : '=');
  }
  return o;
});
exp('atob', s => {
  s = S(s).replace(/[\s=]+/g, ''); let o = '', bits = 0, n = 0;
  for (const ch of s) { const v = B64.indexOf(ch); if (v < 0) throw new Error('Ungueltige Base64-Zeichenfolge'); bits = (bits << 6) | v; n += 6; if (n >= 8) { n -= 8; o += String.fromCharCode((bits >> n) & 255); } }
  return o;
});
exp('TextEncoder', class TextEncoder {
  get encoding() { return 'utf-8'; }
  encode(s = '') { s = S(s); const o = []; for (const ch of s) { let c = ch.codePointAt(0); if (c >= 0xD800 && c < 0xE000) c = 0xFFFD; if (c < 0x80) o.push(c); else if (c < 0x800) o.push(0xC0 | (c >> 6), 0x80 | (c & 63)); else if (c < 0x10000) o.push(0xE0 | (c >> 12), 0x80 | ((c >> 6) & 63), 0x80 | (c & 63)); else o.push(0xF0 | (c >> 18), 0x80 | ((c >> 12) & 63), 0x80 | ((c >> 6) & 63), 0x80 | (c & 63)); } return new Uint8Array(o); }
});
exp('TextDecoder', class TextDecoder {
  constructor(l, o) { this.encoding = (l || 'utf-8').toLowerCase(); this.ignoreBOM = !!(o && o.ignoreBOM); this.fatal = !!(o && o.fatal); }
  decode(b) { if (!b) return ''; const u8 = b instanceof ArrayBuffer ? null : new Uint8Array(b.buffer, b.byteOffset, b.byteLength); if (/^utf-?8$/.test(this.encoding)) { const r = D.utf8(u8 ? u8.buffer.slice(u8.byteOffset, u8.byteOffset + u8.byteLength) : b); return !this.ignoreBOM && r.charCodeAt(0) === 0xFEFF ? r.slice(1) : r; } const u = u8 || new Uint8Array(b); let o = ''; for (let i = 0; i < u.length; i++) o += String.fromCharCode(u[i]); return o; }
});
exp('structuredClone', function sc(v, seen = new Map()) {
  if (v === null || typeof v !== 'object') { if (typeof v === 'function' || typeof v === 'symbol') throw new Error('Wert kann nicht geklont werden'); return v; }
  if (seen.has(v)) return seen.get(v);
  if (v instanceof Date) return new Date(v.getTime());
  if (v instanceof RegExp) return new RegExp(v.source, v.flags);
  if (v instanceof Map) { const m = new Map(); seen.set(v, m); for (const [a, b] of v) m.set(sc(a, seen), sc(b, seen)); return m; }
  if (v instanceof Set) { const s = new Set(); seen.set(v, s); for (const a of v) s.add(sc(a, seen)); return s; }
  if (ArrayBuffer.isView(v)) return new v.constructor(v);
  if (Array.isArray(v)) { const a = []; seen.set(v, a); for (const x of v) a.push(sc(x, seen)); return a; }
  const o = {}; seen.set(v, o); for (const k of Object.keys(v)) o[k] = sc(v[k], seen); return o;
});
exp('crypto', {
  getRandomValues(a) { const max = a.BYTES_PER_ELEMENT >= 4 ? 4294967296 : 1 << (8 * a.BYTES_PER_ELEMENT); for (let i = 0; i < a.length; i++) a[i] = Math.floor(Math.random() * max); return a; },
  randomUUID() { return 'xxxxxxxx-xxxx-4xxx-yxxx-xxxxxxxxxxxx'.replace(/[xy]/g, c => { const r = Math.random() * 16 | 0; return (c === 'x' ? r : (r & 3 | 8)).toString(16); }); },
  subtle: undefined,
});
class AbortSignal extends EventTarget { constructor() { super(); this.aborted = false; this.reason = undefined; this.onabort = null; } throwIfAborted() { if (this.aborted) throw this.reason; } static abort(r) { const s = new AbortSignal(); s.aborted = true; s.reason = r; return s; } }
class AbortController { constructor() { this.signal = new AbortSignal(); } abort(r) { const s = this.signal; if (s.aborted) return; s.aborted = true; s.reason = r === undefined ? new Error('Abgebrochen') : r; const ev = new Event('abort'); if (typeof s.onabort === 'function') s.onabort(ev); dispatch(s, ev); } }
exp('AbortController', AbortController); exp('AbortSignal', AbortSignal);
class DOMException extends Error { constructor(m = '', n = 'Error') { super(m); this.name = n; this.code = 0; } }
exp('DOMException', DOMException);


/* ───────── WebAssembly (Engine: wasm.c / wasm_run.c, Anbindung: qjs_wasm.c; hier die JavaScript-Schnittstelle) ───────── */
(function () {
  const OP = { COMPILE: 0, VALIDATE: 1, MODINFO: 2, CUSTOM: 3, INSTANTIATE: 4, CALL: 5, MEM_NEW: 6, MEM_GROW: 7, MEM_BUF: 8, MEM_PAGES: 9, TAB_NEW: 10, TAB_GET: 11, TAB_SET: 12, TAB_GROW: 13, TAB_LEN: 14, GLOB_NEW: 15, GLOB_GET: 16, GLOB_SET: 17, FUNC_INFO: 18, GLOB_INFO: 19, TAB_INFO: 20, MEM_INFO: 21 };
  class CompileError extends Error { constructor(m) { super(m); } }
  class LinkError extends Error { constructor(m) { super(m); } }
  class RuntimeError extends Error { constructor(m) { super(m); } }
  for (const [C, n] of [[CompileError, 'CompileError'], [LinkError, 'LinkError'], [RuntimeError, 'RuntimeError']]) {
    Object.defineProperty(C, 'name', { value: n, configurable: true });
    Object.defineProperty(C.prototype, 'name', { value: n, writable: true, configurable: true });
  }
  const H = new WeakMap();                        /* Objekt -> Handle der Engine */
  const fcache = new Map(), mcache = new Map(), tcache = new Map(), gcache = new Map();
  const tag = (C, n) => Object.defineProperty(C.prototype, Symbol.toStringTag, { value: n, configurable: true });
  const bytesOf = (b, who) => {
    if (b instanceof ArrayBuffer) return b;
    if (ArrayBuffer.isView(b)) return b.buffer.slice(b.byteOffset, b.byteOffset + b.byteLength);
    throw new TypeError(who + ': Argument 0 must be a buffer source');
  };
  const trap = (m) => m === 'Maximum call stack size exceeded' ? new RangeError(m) : new RuntimeError(m);
  const u32 = (v, who, what, max) => {
    const n = Number(v);
    if (!Number.isFinite(n) || n < 0 || n > 4294967295) throw new TypeError(who + ": Property '" + what + "': value " + v + ' is ' + (n < 0 ? 'below the lower bound' : 'not a valid number'));
    if (max !== undefined && n > max) throw new RangeError(who + ": Property '" + what + "': value " + n + ' is above the upper bound ' + max);
    return Math.floor(n);
  };
  const needNew = (nt, n) => { if (nt === undefined) throw new TypeError("WebAssembly." + n + " must be invoked with 'new'"); };
  const fnOf = (h) => {
    let f = fcache.get(h); if (f) return f;
    const info = D.wasm(OP.FUNC_INFO, h);
    f = function () { const r = D.wasm(OP.CALL, h, arguments); if (r[0]) throw trap(r[1]); return r[1]; };
    Object.defineProperty(f, 'name', { value: String(info[1]), configurable: true });
    Object.defineProperty(f, 'length', { value: info[0], configurable: true });
    hide(f, '__wf', h); fcache.set(h, f); return f;
  };
  Object.defineProperty(G, '__wasmMk', { value: fnOf, configurable: true });
  class Module {
    constructor(bytes) {
      needNew(new.target, 'Module');
      const r = D.wasm(OP.COMPILE, bytesOf(bytes, 'WebAssembly.Module()'));
      if (r[0]) throw new CompileError('WebAssembly.Module(): ' + r[1]);
      H.set(this, r[1]);
    }
    static imports(m) { if (!H.has(m)) throw new TypeError('WebAssembly.Module.imports(): Argument 0 must be a WebAssembly.Module'); return D.wasm(OP.MODINFO, H.get(m), 0).map(([module, name, kind]) => ({ module, name, kind })); }
    static exports(m) { if (!H.has(m)) throw new TypeError('WebAssembly.Module.exports(): Argument 0 must be a WebAssembly.Module'); return D.wasm(OP.MODINFO, H.get(m), 1).map(([name, kind]) => ({ name, kind })); }
    static customSections(m, name) {
      if (!H.has(m)) throw new TypeError('WebAssembly.Module.customSections(): Argument 0 must be a WebAssembly.Module');
      if (name === undefined) throw new TypeError('WebAssembly.Module.customSections(): Argument 1 is required');
      return D.wasm(OP.CUSTOM, H.get(m), String(name));
    }
  }
  tag(Module, 'WebAssembly.Module');
  const memOf = (h) => { let m = mcache.get(h); if (m) return m; m = Object.create(Memory.prototype); H.set(m, h); mcache.set(h, m); return m; };
  const tabOf = (h) => { let t = tcache.get(h); if (t) return t; t = Object.create(Table.prototype); H.set(t, h); tcache.set(h, t); return t; };
  const globOf = (h) => { let g = gcache.get(h); if (g) return g; g = Object.create(Global.prototype); H.set(g, h); gcache.set(h, g); return g; };
  const wrap = (kind, h) => kind === 'function' ? fnOf(h) : kind === 'memory' ? memOf(h) : kind === 'table' ? tabOf(h) : globOf(h);
  const linkImports = (module, imports, who) => {
    const mh = H.get(module);
    const infos = D.wasm(OP.MODINFO, mh, 0);
    if (infos.length && imports === undefined) throw new TypeError(who + ': Imports argument must be present and must be an object');
    if (imports !== undefined && (imports === null || (typeof imports !== 'object' && typeof imports !== 'function'))) throw new TypeError(who + ': Argument 1 must be an object');
    const res = [];
    infos.forEach(([mod, name, kind, gt, gm], i) => {
      const ns = imports[mod];
      if (ns === null || ns === undefined || (typeof ns !== 'object' && typeof ns !== 'function')) throw new TypeError(who + ': Import #' + i + ' "' + mod + '": module is not an object or function');
      const v = ns[name];
      const pre = who + ': Import #' + i + ' "' + mod + '" "' + name + '": ';
      if (kind === 'function') {
        if (typeof v !== 'function') throw new LinkError(pre + 'function import requires a callable');
        res.push(typeof v.__wf === 'number' ? ['f', v.__wf] : ['j', v]);
      } else if (kind === 'memory') {
        if (!(v instanceof Memory)) throw new LinkError(pre + 'memory import must be a WebAssembly.Memory object');
        res.push(['m', H.get(v)]);
      } else if (kind === 'table') {
        if (!(v instanceof Table)) throw new LinkError(pre + 'table import requires a WebAssembly.Table');
        res.push(['t', H.get(v)]);
      } else {
        if (v instanceof Global) res.push(['g', H.get(v)]);
        else if (gm) throw new LinkError(pre + 'imported mutable global must be a WebAssembly.Global object');
        else if (gt === 'i64') { if (typeof v !== 'bigint') throw new LinkError(pre + 'global import must be a BigInt'); res.push(['v', v]); }
        else if (gt === 'i32' || gt === 'f32' || gt === 'f64') { if (typeof v !== 'number') throw new LinkError(pre + 'global import must be a number, valid Wasm reference, or WebAssembly.Global object'); res.push(['v', v]); }
        else if (gt === 'externref') res.push(['v', v]);
        else throw new LinkError(pre + 'global import must be a number, valid Wasm reference, or WebAssembly.Global object');
      }
    });
    return res;
  };
  const instanziieren = (self, module, imports, who) => {
    if (!H.has(module) || !(module instanceof Module)) throw new TypeError(who + ': Argument 0 must be a WebAssembly.Module');
    const res = linkImports(module, imports, who);
    const r = D.wasm(OP.INSTANTIATE, H.get(module), res);
    if (r[0]) {
      const m = who + ': ' + r[2];
      throw r[1] === 'link' ? new LinkError(m) : r[1] === 'oom' ? new RangeError(who + ': Out of memory: Cannot allocate Wasm memory for new instance') : new RuntimeError(m);
    }
    H.set(self, r[1]);
    const ex = Object.create(null);
    for (const [name, kind, h] of r[2]) ex[name] = wrap(kind, h);
    Object.freeze(ex);
    hide(self, '__ex', ex);
  };
  class Instance {
    constructor(module, imports) { needNew(new.target, 'Instance'); instanziieren(this, module, imports, 'WebAssembly.Instance()'); }
    get exports() { return this.__ex; }
  }
  tag(Instance, 'WebAssembly.Instance');
  class Memory {
    constructor(d) {
      needNew(new.target, 'Memory');
      if (d === null || typeof d !== 'object') throw new TypeError('WebAssembly.Memory(): Argument 0 must be a memory descriptor');
      if (d.initial === undefined) throw new TypeError("WebAssembly.Memory(): Property 'initial' is required");
      const ini = u32(d.initial, 'WebAssembly.Memory()', 'initial', 65536);
      const max = d.maximum === undefined ? -1 : u32(d.maximum, 'WebAssembly.Memory()', 'maximum', 65536);
      if (max >= 0 && max < ini) throw new RangeError("WebAssembly.Memory(): Property 'maximum': value " + max + ' is below the lower bound ' + ini);
      if (d.shared) throw new TypeError('WebAssembly.Memory(): shared memory (threads) is not supported');
      const h = D.wasm(OP.MEM_NEW, ini, max);
      if (h < 0) throw new RangeError('WebAssembly.Memory(): could not allocate memory');
      H.set(this, h); mcache.set(h, this);
    }
    get buffer() { return D.wasm(OP.MEM_BUF, H.get(this)); }
    grow(n) {
      const d = u32(n, 'WebAssembly.Memory.grow()', 'delta');
      const r = D.wasm(OP.MEM_GROW, H.get(this), d);
      if (r < 0) throw new RangeError('WebAssembly.Memory.grow(): Maximum memory size exceeded');
      return r;
    }
  }
  tag(Memory, 'WebAssembly.Memory');
  class Table {
    constructor(d, init) {
      needNew(new.target, 'Table');
      if (d === null || typeof d !== 'object') throw new TypeError('WebAssembly.Table(): Argument 0 must be a table descriptor');
      const el = d.element === 'anyfunc' || d.element === 'funcref' ? 0 : d.element === 'externref' ? 1 : -1;
      if (el < 0) throw new TypeError("WebAssembly.Table(): Descriptor property 'element' must be a WebAssembly reference type");
      if (d.initial === undefined) throw new TypeError("WebAssembly.Table(): Property 'initial' is required");
      const ini = u32(d.initial, 'WebAssembly.Table()', 'initial', 10000000);
      const max = d.maximum === undefined ? -1 : u32(d.maximum, 'WebAssembly.Table()', 'maximum');
      if (max >= 0 && max < ini) throw new RangeError("WebAssembly.Table(): Property 'maximum': value " + max + ' is below the lower bound ' + ini);
      const h = D.wasm(OP.TAB_NEW, el, ini, max, ...(arguments.length > 1 ? [init] : []));
      if (h < 0) throw new RangeError('WebAssembly.Table(): could not allocate table');
      H.set(this, h); tcache.set(h, this);
    }
    get length() { return D.wasm(OP.TAB_LEN, H.get(this)); }
    get(i) {
      const h = H.get(this); const info = D.wasm(OP.TAB_INFO, h); const n = Number(i);
      if (!(n >= 0 && n < info[1])) throw new RangeError('WebAssembly.Table.get(): invalid address ' + i + ' in ' + (info[0] ? 'externref' : 'funcref') + ' table of size ' + info[1]);
      const r = D.wasm(OP.TAB_GET, h, Math.floor(n));
      return info[0] === 0 && typeof r === 'number' ? fnOf(r) : r;
    }
    set(i, v) {
      const h = H.get(this); const info = D.wasm(OP.TAB_INFO, h); const n = Number(i);
      if (!(n >= 0 && n < info[1])) throw new RangeError('WebAssembly.Table.set(): invalid address ' + i + ' in ' + (info[0] ? 'externref' : 'funcref') + ' table of size ' + info[1]);
      if (!D.wasm(OP.TAB_SET, h, Math.floor(n), ...(arguments.length > 1 ? [v] : []))) throw new RangeError('WebAssembly.Table.set(): invalid address');
    }
    grow(n, v) {
      const d = u32(n, 'WebAssembly.Table.grow()', 'delta');
      const r = D.wasm(OP.TAB_GROW, H.get(this), d, ...(arguments.length > 1 ? [v] : []));
      if (r < 0) throw new RangeError('WebAssembly.Table.grow(): failed to grow table by ' + d);
      return r;
    }
  }
  tag(Table, 'WebAssembly.Table');
  const GTYPES = ['i32', 'i64', 'f32', 'f64', 'externref', 'anyfunc'];
  class Global {
    constructor(d, v) {
      needNew(new.target, 'Global');
      if (d === null || typeof d !== 'object') throw new TypeError('WebAssembly.Global(): Argument 0 must be a global descriptor');
      const t = d.value === 'funcref' ? 'anyfunc' : d.value;
      if (!GTYPES.includes(t)) throw new TypeError("WebAssembly.Global(): Descriptor property 'value' must be a WebAssembly type");
      const h = D.wasm(OP.GLOB_NEW, t, !!d.mutable, ...(arguments.length > 1 ? [v] : []));
      if (h < 0) throw new RangeError('WebAssembly.Global(): could not allocate global');
      H.set(this, h); gcache.set(h, this);
    }
    get value() { return D.wasm(OP.GLOB_GET, H.get(this)); }
    set value(v) {
      const h = H.get(this);
      if (!D.wasm(OP.GLOB_INFO, h)[1]) throw new TypeError("WebAssembly.Global.value: Can't set the value of an immutable global.");
      D.wasm(OP.GLOB_SET, h, v);
    }
    valueOf() { return D.wasm(OP.GLOB_GET, H.get(this)); }
  }
  tag(Global, 'WebAssembly.Global');
  const WebAssembly = {
    Module, Instance, Memory, Table, Global, CompileError, LinkError, RuntimeError,
    validate(b) { return D.wasm(OP.VALIDATE, bytesOf(b, 'WebAssembly.validate()')); },
    compile(b) { return new Promise((res, rej) => { try { res(new Module(b)); } catch (e) { rej(e); } }); },
    instantiate(src, imports) {
      return new Promise((res, rej) => {
        try {
          if (src instanceof Module) { const i = Object.create(Instance.prototype); instanziieren(i, src, imports, 'WebAssembly.instantiate()'); res(i); return; }
          const m = new Module(src);
          const i = Object.create(Instance.prototype); instanziieren(i, m, imports, 'WebAssembly.instantiate()');
          res({ module: m, instance: i });
        } catch (e) { rej(e); }
      });
    },
    compileStreaming(src) { return Promise.resolve(src).then(r => r.arrayBuffer()).then(b => WebAssembly.compile(b)); },
    instantiateStreaming(src, imports) { return Promise.resolve(src).then(r => r.arrayBuffer()).then(b => WebAssembly.instantiate(b, imports)); },
  };
  Object.defineProperty(WebAssembly, Symbol.toStringTag, { value: 'WebAssembly', configurable: true });
  for (const k of Object.keys(WebAssembly)) Object.defineProperty(WebAssembly, k, { enumerable: false, writable: true, configurable: true, value: WebAssembly[k] });
  exp('WebAssembly', WebAssembly);
})();


const STATUSTEXT = { 200: 'OK', 201: 'Created', 202: 'Accepted', 204: 'No Content', 206: 'Partial Content', 301: 'Moved Permanently', 302: 'Found', 303: 'See Other', 304: 'Not Modified', 307: 'Temporary Redirect', 308: 'Permanent Redirect', 400: 'Bad Request', 401: 'Unauthorized', 403: 'Forbidden', 404: 'Not Found', 405: 'Method Not Allowed', 409: 'Conflict', 410: 'Gone', 418: "I'm a teapot", 422: 'Unprocessable Entity', 429: 'Too Many Requests', 500: 'Internal Server Error', 501: 'Not Implemented', 502: 'Bad Gateway', 503: 'Service Unavailable', 504: 'Gateway Timeout' };
const ENC = new TextEncoder();
class Headers {
  constructor(init) {
    this._m = new Map();
    if (init instanceof Headers) init.forEach((v, k) => this.append(k, v));
    else if (init && typeof init[Symbol.iterator] === 'function') for (const [k, v] of init) this.append(k, v);
    else if (init && typeof init === 'object') for (const k of Object.keys(init)) this.append(k, init[k]);
  }
  append(k, v) { k = S(k).toLowerCase(); v = S(v).trim(); this._m.set(k, this._m.has(k) ? this._m.get(k) + ', ' + v : v); }
  set(k, v) { this._m.set(S(k).toLowerCase(), S(v).trim()); }
  get(k) { k = S(k).toLowerCase(); return this._m.has(k) ? this._m.get(k) : null; }
  has(k) { return this._m.has(S(k).toLowerCase()); }
  delete(k) { this._m.delete(S(k).toLowerCase()); }
  forEach(f, t) { for (const k of [...this._m.keys()].sort()) f.call(t, this._m.get(k), k, this); }
  *entries() { for (const k of [...this._m.keys()].sort()) yield [k, this._m.get(k)]; }
  *keys() { for (const [k] of this.entries()) yield k; }
  *values() { for (const [, v] of this.entries()) yield v; }
  [Symbol.iterator]() { return this.entries(); }
}
function parseKopf(roh) {
  const h = new Headers();
  for (const z of S(roh).split('\n')) { const i = z.indexOf(':'); if (i > 0) { const k = z.slice(0, i).trim().toLowerCase(); if (k !== 'set-cookie' && k !== 'set-cookie2') h.append(k, z.slice(i + 1)); } }
  return h;
}
class Blob {
  constructor(teile = [], o = {}) {
    const bs = [...teile].map(p => p instanceof Blob ? new Uint8Array(p._b) : (p instanceof ArrayBuffer ? new Uint8Array(p) : (ArrayBuffer.isView(p) ? new Uint8Array(p.buffer, p.byteOffset, p.byteLength) : ENC.encode(S(p)))));
    let n = 0; for (const b of bs) n += b.length; const u = new Uint8Array(n); let o2 = 0; for (const b of bs) { u.set(b, o2); o2 += b.length; }
    this._b = u.buffer; this.size = n; this.type = S(o.type || '').toLowerCase();
  }
  text() { return Promise.resolve(D.utf8(this._b)); } arrayBuffer() { return Promise.resolve(this._b.slice(0)); }
  stream() { const buf = this._b; let pos = 0; return new ReadableStream({ type: 'bytes', pull(c) { if (pos >= buf.byteLength) { c.close(); return; } const n = Math.min(16384, buf.byteLength - pos); c.enqueue(new Uint8Array(buf.slice(pos, pos + n))); pos += n; } }); }
  slice(a, b, t) { const x = new Blob([], { type: t }); x._b = this._b.slice(a, b); x.size = x._b.byteLength; return x; }
}
exp('Blob', Blob);
exp('File', class File extends Blob { constructor(teile, name, o) { super(teile, o); this.name = S(name); this.lastModified = Date.now(); } });
exp('FileReader', class FileReader extends EventTarget {
  constructor() { super(); this.readyState = 0; this.result = null; this.error = null; this.onload = this.onerror = this.onloadend = null; }
  _lies(b, f) { this.readyState = 1; addT(() => { this.result = f(b._b); this.readyState = 2; for (const t of ['load', 'loadend']) { dispatch(this, new ProgressEvent(t)); } }, 0, [], 0); }
  readAsText(b) { this._lies(b, x => D.utf8(x)); } readAsArrayBuffer(b) { this._lies(b, x => x.slice(0)); }
  readAsDataURL(b) { this._lies(b, x => { const u = new Uint8Array(x); let s = ''; for (let i = 0; i < u.length; i++) s += String.fromCharCode(u[i]); return 'data:' + (b.type || 'application/octet-stream') + ';base64,' + btoa(s); }); }
});
class FormData {
  constructor(form) {
    this._l = [];
    if (form && D.typ(form) === 1) for (const f of D.suche(form, 'input,select,textarea', 0)) {
      const n = D.attr(f, 'name'); if (!n) continue; const t = (D.attr(f, 'type') || 'text').toLowerCase();
      if (D.attr(f, 'disabled') !== null || /^(submit|button|image|reset|file)$/.test(t)) continue;
      if ((t === 'checkbox' || t === 'radio') && !D.haken(f)) continue;
      const v = D.wert(f); this._l.push([n, v == null ? (t === 'checkbox' || t === 'radio' ? 'on' : '') : S(v)]);
    }
  }
  append(k, v) { this._l.push([S(k), v instanceof Blob ? v : S(v)]); } set(k, v) { k = S(k); const i = this._l.findIndex(x => x[0] === k); this.delete(k); this._l.splice(Math.max(0, i), 0, [k, v instanceof Blob ? v : S(v)]); }
  get(k) { const x = this._l.find(y => y[0] === S(k)); return x ? x[1] : null; } getAll(k) { return this._l.filter(y => y[0] === S(k)).map(y => y[1]); }
  has(k) { return this._l.some(y => y[0] === S(k)); } delete(k) { this._l = this._l.filter(y => y[0] !== S(k)); }
  forEach(f, t) { for (const [k, v] of this._l) f.call(t, v, k, this); }
  *entries() { yield* this._l; } *keys() { for (const [k] of this._l) yield k; } *values() { for (const [, v] of this._l) yield v; } [Symbol.iterator]() { return this.entries(); }
}
exp('FormData', FormData);
class ProgressEvent extends Event { constructor(t, o) { super(t, o); initFelder(this, o, { lengthComputable: false, loaded: 0, total: 0 }); } }
exp('ProgressEvent', ProgressEvent);
/* Anfragekoerper -> { buf: ArrayBuffer|null, ct } */
function toBuf(b) {
  if (b == null) return { buf: null, ct: '' };
  if (b instanceof Blob) return { buf: b._b.slice(0), ct: b.type };
  if (b instanceof ArrayBuffer) return { buf: b.slice(0), ct: '' };
  if (ArrayBuffer.isView(b)) return { buf: b.buffer.slice(b.byteOffset, b.byteOffset + b.byteLength), ct: '' };
  if (b instanceof URLSearchParams) return { buf: ENC.encode(b.toString()).buffer, ct: 'application/x-www-form-urlencoded;charset=UTF-8' };
  if (b instanceof FormData) {
    const gr = '----Win95OSForm' + Math.random().toString(36).slice(2); let s = '';
    for (const [k, v] of b._l) s += '--' + gr + '\r\nContent-Disposition: form-data; name="' + k.replace(/["\r\n]/g, '_') + '"' + (v instanceof Blob ? '; filename="' + (v.name || 'blob') + '"\r\nContent-Type: ' + (v.type || 'application/octet-stream') + '\r\n\r\n' + D.utf8(v._b) : '\r\n\r\n' + v) + '\r\n';
    return { buf: ENC.encode(s + '--' + gr + '--\r\n').buffer, ct: 'multipart/form-data; boundary=' + gr };
  }
  return { buf: ENC.encode(S(b)).buffer, ct: 'text/plain;charset=UTF-8' };
}
function dekodiere(buf, ct) {
  const m = /charset\s*=\s*"?([\w-]+)/i.exec(ct || '');
  if (m && /^(iso-8859-1|latin1|windows-1252|us-ascii)$/i.test(m[1])) { const u = new Uint8Array(buf); let s = ''; for (let i = 0; i < u.length; i += 8192) s += String.fromCharCode.apply(null, u.subarray(i, i + 8192)); return s; }
  const s = D.utf8(buf); return s.charCodeAt(0) === 0xFEFF ? s.slice(1) : s;
}
class Response {
  constructor(body = null, init = {}) {
    this._sq = (typeof ReadableStream === 'function' && body instanceof ReadableStream) ? body : null; const b = this._sq ? { buf: null, ct: '' } : toBuf(body); this._buf = b.buf || new ArrayBuffer(0); this.status = init.status === undefined ? 200 : +init.status; this.statusText = init.statusText === undefined ? (STATUSTEXT[this.status] || '') : S(init.statusText);
    this.headers = new Headers(init.headers); if (b.ct && !this.headers.has('content-type')) this.headers.set('content-type', b.ct);
    this.url = ''; this.redirected = false; this.type = 'default'; this._used = false;
  }
  get ok() { return this.status >= 200 && this.status < 300; } get bodyUsed() { return this._used || (!!this._bs && this._bs.locked); }
  get body() {
    if (this._sq) return this._sq;
    if (this._bs) return this._bs;
    if (this._buf.byteLength === 0 && (this.status === 204 || this.status === 304 || this.status === 0)) return null;
    const buf = this._buf, me = this; let pos = 0;
    return (this._bs = new ReadableStream({ type: 'bytes', pull(c) { if (pos >= buf.byteLength) { c.close(); return; } const n = Math.min(16384, buf.byteLength - pos); c.enqueue(new Uint8Array(buf.slice(pos, pos + n))); pos += n; me._used = true; } }));
  }
  _voll() {   /* ganzer Koerper (Puffer oder Datenstrom) als ArrayBuffer */
    if (!this._sq) return Promise.resolve(this._buf);
    const r = this._sq.getReader(), teile = []; let n = 0;
    const schritt = () => r.read().then(x => { if (x.done) { const u = new Uint8Array(n); let o = 0; for (const t of teile) { u.set(t, o); o += t.length; } return u.buffer; } const c = x.value instanceof Uint8Array ? x.value : typeof x.value === 'string' ? ENC.encode(x.value) : new Uint8Array(x.value); teile.push(c); n += c.length; return schritt(); });
    return schritt();
  }
  _nimm() { if (this._used) return false; this._used = true; return true; }
  text() { return this._nimm() ? this._voll().then(b => dekodiere(b, this.headers.get('content-type'))) : Promise.reject(new TypeError('Body wurde bereits gelesen')); }
  json() { return this.text().then(t => JSON.parse(t)); }
  arrayBuffer() { return this._nimm() ? this._voll().then(b => b.slice(0)) : Promise.reject(new TypeError('Body wurde bereits gelesen')); }
  blob() { if (!this._nimm()) return Promise.reject(new TypeError('Body wurde bereits gelesen')); return this._voll().then(b => new Blob([b], { type: this.headers.get('content-type') || '' })); }
  formData() { return Promise.reject(new TypeError('Response.formData wird nicht unterstuetzt')); }
  clone() { if (this._used) throw new TypeError('Body wurde bereits gelesen'); const r = new Response(null, { status: this.status, statusText: this.statusText, headers: this.headers }); r._buf = this._buf; if (this._sq) { const [a, b2] = this._sq.tee(); this._sq = a; r._sq = b2; } r.url = this.url; r.redirected = this.redirected; r.type = this.type; return r; }
  static error() { const r = new Response(null, { status: 0 }); r.type = 'error'; return r; }
  static json(d, init) { const r = new Response(JSON.stringify(d), init); r.headers.set('content-type', 'application/json'); return r; }
  static redirect(u, s = 302) { return new Response(null, { status: s, headers: { location: S(u) } }); }
}
exp('Response', Response); exp('Headers', Headers);
class Request {
  constructor(input, init = {}) {
    if (input instanceof Request) { init = Object.assign({ method: input.method, headers: input.headers, body: input._body, signal: input.signal, credentials: input.credentials }, init); input = input.url; }
    this.url = aufloesen(input); this.method = S(init.method || 'GET').toUpperCase(); this.headers = new Headers(init.headers); this._body = init.body === undefined ? null : init.body;
    if ((this.method === 'GET' || this.method === 'HEAD') && this._body != null) throw new TypeError('Anfrage mit GET oder HEAD darf keinen Koerper haben');
    this.signal = init.signal || null; this.credentials = init.credentials || 'same-origin'; this.mode = init.mode || 'cors'; this.cache = init.cache || 'default'; this.redirect = init.redirect || 'follow'; this.referrer = ''; this.integrity = ''; this.keepalive = !!init.keepalive;
  }
  clone() { return new Request(this); }
  text() { return Promise.resolve(this._body == null ? '' : D.utf8(toBuf(this._body).buf || new ArrayBuffer(0))); }
}
exp('Request', Request);

/* ───────── Cache API (window.caches, auch in Workern und im Service Worker). Speicher: swcache.c (Kernel-Heap, ueberlebt Seitenwechsel,
 * nicht den Neustart). Antworten mit "Vary" werden gegen die Anfrage-Kopfzeilen geprueft; Grenze: 64 MB insgesamt, 16 MB je Antwort. ───────── */
(function () {
  const CO = { OPEN: 0, HAS: 1, DELETE: 2, NAMES: 3, MATCH: 4, PUT: 5, DEL: 6, KEYS: 7, MATCHALL: 8, USAGE: 9 };
  const kopfText = (h) => { let s = ''; h.forEach((v, k) => { s += k + ': ' + v + '\n'; }); return s; };
  const mkReq = (r) => r instanceof Request ? r : new Request(r);
  const fl = (o) => o ? (o.ignoreSearch ? 1 : 0) | (o.ignoreMethod ? 2 : 0) | (o.ignoreVary ? 4 : 0) : 0;
  const mkRes = (a) => { const r = new Response(null, { status: a[0], statusText: a[1], headers: parseKopf(a[2]) }); r._buf = a[3]; r.url = a[4]; r.type = a[5] || 'basic'; return r; };
  const ID = new WeakMap();
  const schemaOk = (rq) => /^https?:\/\//i.test(rq.url);
  class Cache {
    constructor() { throw new TypeError('Illegal constructor'); }
    match(req, o) {
      return new Promise((ok, fail) => {
        try {
          const rq = mkReq(req);
          if (rq.method !== 'GET' && !(o && o.ignoreMethod)) return ok(undefined);
          const a = D.cache(CO.MATCH, ID.get(this), rq.url, rq.method, kopfText(rq.headers), fl(o));
          ok(a ? mkRes(a) : undefined);
        } catch (e) { fail(e); }
      });
    }
    matchAll(req, o) {
      return new Promise((ok, fail) => {
        try {
          let a;
          if (req === undefined) a = D.cache(CO.MATCHALL, ID.get(this), undefined, 'GET', '', 2);
          else { const rq = mkReq(req); a = (rq.method !== 'GET' && !(o && o.ignoreMethod)) ? [] : D.cache(CO.MATCHALL, ID.get(this), rq.url, rq.method, kopfText(rq.headers), fl(o)); }
          ok(a.map(mkRes));
        } catch (e) { fail(e); }
      });
    }
    add(req) { return this.addAll([req]); }
    addAll(reqs) {
      return new Promise((ok, fail) => {
        let rqs; try { rqs = [...reqs].map(mkReq); } catch (e) { return fail(e); }
        for (const rq of rqs) if (!schemaOk(rq) || rq.method !== 'GET') return fail(new TypeError('Cache.addAll(): nur GET-Anfragen mit http/https sind erlaubt'));
        Promise.all(rqs.map(rq => fetch(rq))).then(async (rs) => {
          for (const r of rs) {
            if (!r.ok || r.status === 206) throw new TypeError('Cache.addAll(): Anfrage fehlgeschlagen (Status ' + r.status + ')');
            if ((r.headers.get('vary') || '').split(',').some(x => x.trim() === '*')) throw new TypeError('Cache.addAll(): Antwort mit Vary: * ist nicht erlaubt');
          }
          for (let i = 0; i < rqs.length; i++) await this.put(rqs[i], rs[i]);
        }).then(() => ok(undefined), fail);
      });
    }
    put(req, res) {
      return new Promise((ok, fail) => {
        let rq; try { rq = mkReq(req); } catch (e) { return fail(e); }
        if (!schemaOk(rq)) return fail(new TypeError('Cache.put(): nur http/https-Adressen sind erlaubt'));
        if (rq.method !== 'GET') return fail(new TypeError('Cache.put(): nur GET-Anfragen sind erlaubt'));
        if (!(res instanceof Response)) return fail(new TypeError('Cache.put(): Argument 2 muss eine Response sein'));
        if (res.status === 206) return fail(new TypeError('Cache.put(): Antwort mit Status 206 ist nicht erlaubt'));
        if ((res.headers.get('vary') || '').split(',').some(x => x.trim() === '*')) return fail(new TypeError('Cache.put(): Antwort mit Vary: * ist nicht erlaubt'));
        if (res.bodyUsed) return fail(new TypeError('Cache.put(): Der Koerper der Antwort wurde bereits gelesen'));
        res._nimm();
        res._voll().then((buf) => {
          if (!D.cache(CO.PUT, ID.get(this), rq.url, rq.method, kopfText(rq.headers), res.status, res.statusText || '', kopfText(res.headers), buf, res.type || 'basic', res.url || ''))
            throw new DOMException('Cache.put(): Kein Platz im Cache (Grenze 64 MB insgesamt, 16 MB je Antwort)', 'QuotaExceededError');
          ok(undefined);
        }).catch(fail);
      });
    }
    delete(req, o) {
      return new Promise((ok, fail) => { try { const rq = mkReq(req); ok(D.cache(CO.DEL, ID.get(this), rq.url, rq.method, fl(o))); } catch (e) { fail(e); } });
    }
    keys(req, o) {
      return new Promise((ok, fail) => {
        try {
          let a;
          if (req === undefined) a = D.cache(CO.KEYS, ID.get(this), undefined, 'GET', 2);
          else { const rq = mkReq(req); a = D.cache(CO.KEYS, ID.get(this), rq.url, rq.method, fl(o)); }
          ok(a.map(k => new Request(k[0], { method: k[1], headers: parseKopf(k[2]) })));
        } catch (e) { fail(e); }
      });
    }
  }
  Object.defineProperty(Cache.prototype, Symbol.toStringTag, { value: 'Cache', configurable: true });
  const neuCache = (id) => { const c = Object.create(Cache.prototype); ID.set(c, id); return c; };
  class CacheStorage {
    constructor() { throw new TypeError('Illegal constructor'); }
    open(name) { return new Promise((ok, fail) => { const id = D.cache(CO.OPEN, S(name)); if (!id) return fail(new DOMException('CacheStorage.open(): Zu viele Caches (hoechstens 24) oder Name zu lang', 'QuotaExceededError')); ok(neuCache(id)); }); }
    has(name) { return Promise.resolve(D.cache(CO.HAS, S(name))); }
    delete(name) { return Promise.resolve(D.cache(CO.DELETE, S(name))); }
    keys() { return Promise.resolve(D.cache(CO.NAMES)); }
    match(req, o) {
      return new Promise((ok, fail) => {
        try {
          const rq = mkReq(req);
          if (rq.method !== 'GET' && !(o && o.ignoreMethod)) return ok(undefined);
          let id = 0;
          if (o && o.cacheName !== undefined) { if (!D.cache(CO.HAS, S(o.cacheName))) return ok(undefined); id = D.cache(CO.OPEN, S(o.cacheName)); }
          const a = D.cache(CO.MATCH, id, rq.url, rq.method, kopfText(rq.headers), fl(o));
          ok(a ? mkRes(a) : undefined);
        } catch (e) { fail(e); }
      });
    }
  }
  Object.defineProperty(CacheStorage.prototype, Symbol.toStringTag, { value: 'CacheStorage', configurable: true });
  const cs = Object.create(CacheStorage.prototype);
  exp('Cache', Cache); exp('CacheStorage', CacheStorage);
  /* "sicherer Kontext": https, localhost, file:. ABWEICHUNG von Browsern: auch Adressen im privaten Netz (10.x, 172.16-31.x, 192.168.x, 127.x) gelten als sicher,
   * damit sich Seiten im lokalen Netz (Testserver) ausprobieren lassen. */
  const sicher = (href) => {
    try {
      const u = new URL(href); if (u.protocol === 'https:' || u.protocol === 'file:' || u.protocol === 'about:' || u.protocol === 'data:') return true;
      if (u.protocol !== 'http:') return false;
      const h = u.hostname;
      return h === 'localhost' || h.endsWith('.localhost') || h === '[::1]' || /^127\./.test(h) || /^10\./.test(h) || /^192\.168\./.test(h) || /^172\.(1[6-9]|2\d|3[01])\./.test(h);
    } catch (e) { return false; }
  };
  hide(G, '__sicher', sicher);
  const ort = () => typeof INFO !== 'undefined' ? INFO[0] : G.location.href;   /* im Worker: Adresse des Skripts */
  if (sicher(ort())) exp('caches', cs);
})();

/* ───────── Web Streams: ReadableStream, WritableStream, TransformStream, TextDecoderStream, TextEncoderStream ─────────
 * Reine JavaScript-Umsetzung (WHATWG Streams, ohne BYOB-Zeitplanung). Antworten von fetch() liegen schon komplett im Speicher; Response.body liefert sie
 * in 16-KB-Stuecken -- Programme, die response.body.getReader() benutzen, laufen, ohne dass die Daten schon waehrend des Ladens ankommen. */
class ReadableStreamDefaultReader {
  constructor(st) {
    if (st._reader) throw new TypeError('ReadableStream ist bereits gesperrt');
    hide(this, '_st', st); st._reader = this;
    hide(this, '_cl', new Promise((res, rej) => { this._clRes = res; this._clRej = rej; })); this._cl.catch(() => { });
    if (st._zu === 'closed') this._clRes(); else if (st._zu === 'errored') this._clRej(st._fehler);
  }
  get closed() { return this._cl; }
  read(view) { if (!this._st) return Promise.reject(new TypeError('Leser wurde freigegeben')); return this._st._lesen(); }
  cancel(g) { return this._st ? this._st.cancel(g) : Promise.reject(new TypeError('Leser wurde freigegeben')); }
  releaseLock() { if (!this._st) return; const st = this._st; st._reader = null; this._st = null; for (const q of st._anf.splice(0)) q.rej(new TypeError('Leser wurde freigegeben')); }
}
class ReadableStream {
  constructor(quelle = {}, strat = {}) {
    quelle = quelle || {}; strat = strat || {};
    hide(this, '_q', []); hide(this, '_qs', 0); hide(this, '_zu', 'readable'); hide(this, '_fehler', undefined); hide(this, '_reader', null); hide(this, '_anf', []);
    hide(this, '_quelle', quelle); hide(this, '_hwm', strat.highWaterMark !== undefined ? +strat.highWaterMark : (quelle.type === 'bytes' ? 0 : 1)); hide(this, '_groesse', typeof strat.size === 'function' ? strat.size : () => 1);
    hide(this, '_gestartet', false); hide(this, '_zieht', false); hide(this, '_nochmal', false); hide(this, '_schliessen', false);
    const st = this;
    const ctrl = {
      enqueue(c) { if (st._schliessen || st._zu !== 'readable') throw new TypeError('ReadableStream ist geschlossen'); st._einreihen(c); },
      close() { if (st._schliessen || st._zu !== 'readable') throw new TypeError('ReadableStream ist bereits geschlossen'); st._schliessen = true; if (!st._q.length) st._beenden(); },
      error(e) { st._fehlerSetzen(e); },
      get desiredSize() { return st._zu === 'errored' ? null : st._zu === 'closed' ? 0 : st._hwm - st._qs; },
      get byobRequest() { return null; },
    };
    hide(this, '_ctrl', ctrl);
    let r; try { r = quelle.start ? quelle.start(ctrl) : undefined; } catch (e) { this._fehlerSetzen(e); return; }
    Promise.resolve(r).then(() => { st._gestartet = true; st._ziehen(); }, e => st._fehlerSetzen(e));
  }
  get locked() { return !!this._reader; }
  _einreihen(c) {
    if (this._anf.length) this._anf.shift().res({ value: c, done: false });
    else { let g = 1; try { g = +this._groesse(c) || 0; } catch (e) { this._fehlerSetzen(e); return; } this._q.push({ c, g }); this._qs += g; }
    this._ziehen();
  }
  _ziehen() {
    if (!this._gestartet || this._zu !== 'readable' || this._schliessen) return;
    if (!(this._anf.length > 0 || this._hwm - this._qs > 0)) return;
    if (this._zieht) { this._nochmal = true; return; }
    this._zieht = true;
    let r; try { r = this._quelle.pull ? this._quelle.pull(this._ctrl) : undefined; } catch (e) { this._zieht = false; this._fehlerSetzen(e); return; }
    Promise.resolve(r).then(() => { this._zieht = false; if (this._nochmal) { this._nochmal = false; this._ziehen(); } }, e => this._fehlerSetzen(e));
  }
  _beenden() { this._zu = 'closed'; for (const q of this._anf.splice(0)) q.res({ value: undefined, done: true }); if (this._reader) this._reader._clRes(); }
  _fehlerSetzen(e) { if (this._zu !== 'readable') return; this._zu = 'errored'; this._fehler = e; this._q.length = 0; this._qs = 0; for (const q of this._anf.splice(0)) q.rej(e); if (this._reader) this._reader._clRej(e); }
  _lesen() {
    if (this._q.length) { const x = this._q.shift(); this._qs -= x.g; if (this._schliessen && !this._q.length) this._beenden(); else this._ziehen(); return Promise.resolve({ value: x.c, done: false }); }
    if (this._zu === 'closed') return Promise.resolve({ value: undefined, done: true });
    if (this._zu === 'errored') return Promise.reject(this._fehler);
    const p = new Promise((res, rej) => this._anf.push({ res, rej })); this._ziehen(); return p;
  }
  getReader(opt) { return new ReadableStreamDefaultReader(this); }
  cancel(g) {
    if (this._reader === null || true) { }
    if (this._zu === 'closed') return Promise.resolve();
    if (this._zu === 'errored') return Promise.reject(this._fehler);
    this._zu = 'closed'; this._q.length = 0; this._qs = 0; for (const q of this._anf.splice(0)) q.res({ value: undefined, done: true }); if (this._reader) this._reader._clRes();
    let r; try { r = this._quelle.cancel ? this._quelle.cancel(g) : undefined; } catch (e) { return Promise.reject(e); }
    return Promise.resolve(r).then(() => undefined);
  }
  tee() {
    const leser = this.getReader(); let abgebrochen = [false, false], zw = [null, null], fertig = false;
    const zweig = i => new ReadableStream({
      start(c) { zw[i] = c; },
      pull() { if (fertig) return; return leser.read().then(x => { if (x.done) { fertig = true; for (const c of zw) { try { c.close(); } catch (e) { } } return; } for (let k = 0; k < 2; k++) if (!abgebrochen[k]) { try { zw[k].enqueue(x.value); } catch (e) { } } }, e => { for (const c of zw) { try { c.error(e); } catch (x) { } } }); },
      cancel() { abgebrochen[i] = true; if (abgebrochen[0] && abgebrochen[1]) return leser.cancel(); },
    });
    return [zweig(0), zweig(1)];
  }
  pipeTo(ziel, opt = {}) {
    const l = this.getReader(), w = ziel.getWriter();
    const schritt = () => l.read().then(x => { if (x.done) { if (!opt.preventClose) return w.close(); w.releaseLock(); return; } return w.write(x.value).then(schritt); });
    return schritt().catch(e => { if (!opt.preventCancel) l.cancel(e).catch(() => { }); if (!opt.preventAbort) w.abort(e).catch(() => { }); throw e; }).finally(() => { try { l.releaseLock(); } catch (e) { } });
  }
  pipeThrough(paar, opt) { this.pipeTo(paar.writable, opt).catch(() => { }); return paar.readable; }
  values() { const l = this.getReader(); return { next: () => l.read(), return: () => { l.releaseLock(); return Promise.resolve({ done: true, value: undefined }); }, [Symbol.asyncIterator]() { return this; } }; }
  [Symbol.asyncIterator]() { return this.values(); }
  static from(it) {
    if (it instanceof ReadableStream) return it;
    const iter = it[Symbol.asyncIterator] ? it[Symbol.asyncIterator]() : it[Symbol.iterator]();
    return new ReadableStream({ pull(c) { return Promise.resolve(iter.next()).then(x => { if (x.done) c.close(); else c.enqueue(x.value); }); }, cancel(g) { return iter.return ? iter.return(g) : undefined; } });
  }
}
class WritableStreamDefaultWriter {
  constructor(st) {
    if (st._schreiber) throw new TypeError('WritableStream ist bereits gesperrt');
    hide(this, '_st', st); st._schreiber = this;
    hide(this, '_cl', new Promise((res, rej) => { this._clRes = res; this._clRej = rej; })); this._cl.catch(() => { });
  }
  get closed() { return this._cl; } get ready() { return Promise.resolve(); } get desiredSize() { return this._st && this._st._zu === 'writable' ? 1 : null; }
  write(c) { return this._st ? this._st._schreiben(c) : Promise.reject(new TypeError('Schreiber wurde freigegeben')); }
  close() { return this._st ? this._st._schliessen() : Promise.reject(new TypeError('Schreiber wurde freigegeben')); }
  abort(g) { return this._st ? this._st._abbrechen(g) : Promise.reject(new TypeError('Schreiber wurde freigegeben')); }
  releaseLock() { if (this._st) { this._st._schreiber = null; this._st = null; } }
}
class WritableStream {
  constructor(senke = {}, strat = {}) {
    senke = senke || {};
    hide(this, '_senke', senke); hide(this, '_zu', 'writable'); hide(this, '_schreiber', null); hide(this, '_kette', Promise.resolve()); hide(this, '_fehler', undefined);
    const st = this;
    hide(this, '_ctrl', { error(e) { st._zu = 'errored'; st._fehler = e; if (st._schreiber) st._schreiber._clRej(e); }, signal: new AbortController().signal });
    let r; try { r = senke.start ? senke.start(this._ctrl) : undefined; } catch (e) { this._ctrl.error(e); }
    this._kette = Promise.resolve(r).catch(e => { this._ctrl.error(e); });
  }
  get locked() { return !!this._schreiber; }
  getWriter() { return new WritableStreamDefaultWriter(this); }
  _schreiben(c) {
    if (this._zu !== 'writable') return Promise.reject(this._zu === 'errored' ? this._fehler : new TypeError('WritableStream ist geschlossen'));
    const p = this._kette.then(() => { if (this._zu === 'errored') throw this._fehler; return this._senke.write ? this._senke.write(c, this._ctrl) : undefined; });
    this._kette = p.catch(e => { this._ctrl.error(e); }); return p.then(() => undefined);
  }
  _schliessen() {
    if (this._zu !== 'writable') return Promise.reject(new TypeError('WritableStream ist nicht beschreibbar'));
    this._zu = 'closing';
    const p = this._kette.then(() => { if (this._fehler !== undefined) throw this._fehler; return this._senke.close ? this._senke.close() : undefined; });
    return p.then(() => { this._zu = 'closed'; if (this._schreiber) this._schreiber._clRes(); }, e => { this._ctrl.error(e); throw e; });
  }
  _abbrechen(g) {
    if (this._zu === 'closed' || this._zu === 'errored') return Promise.resolve();
    this._zu = 'errored'; this._fehler = g;
    return this._kette.then(() => this._senke.abort ? this._senke.abort(g) : undefined).then(() => { if (this._schreiber) this._schreiber._clRej(g); });
  }
  abort(g) { return this._abbrechen(g); } close() { return this._schliessen(); }
}
class TransformStream {
  constructor(trans = {}, ws, rs) {
    trans = trans || {}; let rc; const me = this;
    const tc = { enqueue(c) { rc.enqueue(c); }, error(e) { rc.error(e); }, terminate() { try { rc.close(); } catch (e) { } }, get desiredSize() { return rc.desiredSize; } };
    this.readable = new ReadableStream({ start(c) { rc = c; }, pull() { }, cancel(g) { } }, rs || { highWaterMark: 0 });
    this.writable = new WritableStream({
      start() { return trans.start ? trans.start(tc) : undefined; },
      write(c) { if (trans.transform) return trans.transform(c, tc); tc.enqueue(c); },
      close() { return Promise.resolve(trans.flush ? trans.flush(tc) : undefined).then(() => { try { rc.close(); } catch (e) { } }); },
      abort(e) { rc.error(e); },
    }, ws);
  }
}
{
  const dec0 = TextDecoder.prototype.decode;
  /* decode(..., { stream: true }): angebrochene UTF-8-Folgen am Ende werden bis zum naechsten Aufruf zurueckgehalten */
  Object.defineProperty(TextDecoder.prototype, 'decode', { configurable: true, writable: true, enumerable: false, value: function decode(b, o) {
    if (!/^utf-?8$/.test(this.encoding)) return dec0.call(this, b);
    let u = b ? (b instanceof ArrayBuffer ? new Uint8Array(b) : new Uint8Array(b.buffer, b.byteOffset, b.byteLength)) : new Uint8Array(0);
    if (this._rest && this._rest.length) { const z = new Uint8Array(this._rest.length + u.length); z.set(this._rest); z.set(u, this._rest.length); u = z; this._rest = null; }
    if (o && o.stream) {
      let i = u.length - 1, n = 0; while (i >= 0 && n < 3 && (u[i] & 0xC0) === 0x80) { i--; n++; }
      if (i >= 0 && u[i] >= 0xC0) { const erw = u[i] >= 0xF0 ? 4 : u[i] >= 0xE0 ? 3 : 2; if (u.length - i < erw) { this._rest = u.slice(i); u = u.subarray(0, i); } }
    }
    return dec0.call(this, u);
  } });
}
exp('ReadableStream', ReadableStream); exp('ReadableStreamDefaultReader', ReadableStreamDefaultReader); exp('WritableStream', WritableStream); exp('WritableStreamDefaultWriter', WritableStreamDefaultWriter); exp('TransformStream', TransformStream);
exp('TextDecoderStream', class TextDecoderStream { constructor(l, o) { const d = new TextDecoder(l, o); const t = new TransformStream({ transform(c, k) { const s = d.decode(c, { stream: true }); if (s) k.enqueue(s); }, flush(k) { const s = d.decode(); if (s) k.enqueue(s); } }); this.readable = t.readable; this.writable = t.writable; this.encoding = d.encoding; this.fatal = false; this.ignoreBOM = false; } });
exp('TextEncoderStream', class TextEncoderStream { constructor() { const t = new TransformStream({ transform(c, k) { k.enqueue(ENC.encode(S(c))); } }); this.readable = t.readable; this.writable = t.writable; this.encoding = 'utf-8'; } });
exp('CountQueuingStrategy', class CountQueuingStrategy { constructor(o) { this.highWaterMark = o.highWaterMark; } size() { return 1; } });
exp('ByteLengthQueuingStrategy', class ByteLengthQueuingStrategy { constructor(o) { this.highWaterMark = o.highWaterMark; } size(c) { return c.byteLength; } });


/* ───────── Service-Worker-Umgebung ───────── */
try { Object.setPrototypeOf(G, EventTarget.prototype); } catch (e) { }
for (const k of ['self', 'globalThis']) exp(k, G);
for (const k of ['addEventListener', 'removeEventListener', 'dispatchEvent']) exp(k, (...a) => EventTarget.prototype[k].apply(G, a));
class WorkerLocation {
  constructor(h) { const u = new URL(h); for (const k of ['href', 'origin', 'protocol', 'host', 'hostname', 'port', 'pathname', 'search', 'hash']) Object.defineProperty(this, k, { value: u[k], enumerable: true }); }
  toString() { return this.href; }
}
const location = new WorkerLocation(INFO[0] || 'about:blank');
exp('location', location); exp('WorkerLocation', WorkerLocation);
exp('name', ''); exp('origin', location.origin); exp('isSecureContext', true); exp('crossOriginIsolated', false);
try { delete G.WebAssembly; } catch (e) { }
class WorkerGlobalScope extends EventTarget { constructor() { illegal(); } }
class ServiceWorkerGlobalScope extends WorkerGlobalScope { constructor() { illegal(); } }
exp('WorkerGlobalScope', WorkerGlobalScope); exp('ServiceWorkerGlobalScope', ServiceWorkerGlobalScope);
exp('navigator', { userAgent: 'Mozilla/5.0 (Win95OS) Win95OS-Browser/3.0', appName: 'Netscape', appVersion: '5.0 (Win95OS)', language: 'de', languages: ['de'], platform: 'Win95OS', hardwareConcurrency: 1, onLine: true, webdriver: false });
exp('performance', { now: () => D.now(), timeOrigin: D.wall(), mark() { }, measure() { }, getEntries: () => [], getEntriesByName: () => [], getEntriesByType: () => [], clearMarks() { }, clearMeasures() { }, toJSON() { return {}; } });
exp('importScripts', function importScripts(...urls) {
  for (const u of urls) {
    const abs = aufloesen(u), src = D.importe(abs);
    if (src === null) throw new DOMException('importScripts: ' + abs + ' wurde nicht vorab geladen (nur Adressen, die als Zeichenkette im Skript stehen, werden vorab geladen)', 'NetworkError');
    (0, eval)(src + '\n//# sourceURL=' + abs);
  }
});
for (const t of ['install', 'activate', 'fetch', 'message', 'messageerror', 'sync', 'periodicsync', 'push', 'notificationclick', 'notificationclose']) {
  if (t === 'message') continue;
  Object.defineProperty(EventTarget.prototype, 'on' + t, {
    configurable: true, enumerable: false,
    get() { const o = OP.get(this); return o && o[t] !== undefined ? o[t] : null; },
    set(f) { let o = OP.get(this); if (!o) OP.set(this, o = Object.create(null)); o[t] = typeof f === 'function' ? f : null; },
  });
}
const INFO2 = D.swinfo();   /* { regId, verId, scope, scriptURL, state } */

/* fetch ueber das Netz (die C-Seite fuehrt die Anfrage aus und ruft __netres) */
let nNr = 0; const nWarte = new Map();
exp('fetch', function fetch(input, init) {
  return new Promise((ok, fail) => {
    let rq; try { rq = new Request(input, init); } catch (e) { return fail(e); }
    if (!/^https?:\/\//i.test(rq.url)) return fail(new TypeError('Failed to fetch'));
    let b; try { b = toBuf(rq._body); } catch (e) { return fail(e); }
    let kopf = ''; rq.headers.forEach((v, k) => { kopf += k + ': ' + v + '\n'; });
    if (b.ct && !rq.headers.has('content-type')) kopf += 'content-type: ' + b.ct + '\n';
    const sig = rq.signal; if (sig && sig.aborted) return fail(sig.reason);
    const id = ++nNr; nWarte.set(id, { ok, fail, rq });
    if (sig) sig.addEventListener('abort', () => { if (nWarte.delete(id)) fail(sig.reason); });
    if (!D.net(id, rq.method, rq.url, kopf, b.buf || null, rq.credentials === 'omit' ? 1 : 0)) { nWarte.delete(id); D.msg('fetch ' + rq.url + ': Netzdienst nicht verfuegbar'); fail(new TypeError('Failed to fetch')); }
  });
});
exp('__netres', function (id, status, url, rk, buf, err) {
  const w = nWarte.get(id); if (!w) return; nWarte.delete(id);
  if (err || !status) { D.msg('fetch ' + w.rq.url + ': ' + (err || 'Netzwerkfehler')); return w.fail(new TypeError('Failed to fetch')); }
  const r = new Response(null, { status, statusText: STATUSTEXT[status] || '', headers: parseKopf(rk) });
  r._buf = buf; r.url = url || w.rq.url; r.redirected = !!url && url !== w.rq.url; r.type = 'basic'; w.ok(r);
});

/* ───────── Ereignisse ───────── */
const kopfText = (h) => { let s = ''; h.forEach((v, k) => { s += k + ': ' + v + '\n'; }); return s; };
class ExtendableEvent extends Event {
  constructor(t, o) { super(t, o); hide(this, '_p', []); hide(this, '_offen', false); }
  waitUntil(p) {
    if (!this._offen && !this._p.length) throw new DOMException('waitUntil() darf nur waehrend des Ereignisses aufgerufen werden', 'InvalidStateError');
    this._p.push(Promise.resolve(p));
  }
}
class InstallEvent extends ExtendableEvent { }
class ActivateEvent extends ExtendableEvent { }
class SyncEvent extends ExtendableEvent { constructor(t, o) { super(t, o); initFelder(this, o, { tag: '', lastChance: false }); } }
class PeriodicSyncEvent extends ExtendableEvent { constructor(t, o) { super(t, o); initFelder(this, o, { tag: '' }); } }
class PushMessageData {
  constructor(d) { hide(this, '_d', d); }
  arrayBuffer() { const d = this._d; return d instanceof ArrayBuffer ? d.slice(0) : new TextEncoder().encode(String(d)).buffer; }
  blob() { return new Blob([this.arrayBuffer()]); } bytes() { return new Uint8Array(this.arrayBuffer()); }
  text() { const d = this._d; return d instanceof ArrayBuffer ? new TextDecoder().decode(d) : String(d); } json() { return JSON.parse(this.text()); }
}
class PushEvent extends ExtendableEvent { constructor(t, o) { super(t, o); initFelder(this, o, { data: null }); if (o && o.data !== undefined && o.data !== null) hide(this, 'data', new PushMessageData(o.data)); } }
class NotificationEvent extends ExtendableEvent { constructor(t, o) { super(t, o); initFelder(this, o, { notification: null, action: '' }); } }
class ExtendableMessageEvent extends ExtendableEvent { constructor(t, o) { super(t, o); initFelder(this, o, { data: null, origin: '', lastEventId: '', source: null, ports: [] }); } }
class FetchEvent extends ExtendableEvent {
  constructor(t, o) {
    super(t, o); initFelder(this, o, { request: null, clientId: '', resultingClientId: '', replacesClientId: '', isReload: false, preloadResponse: Promise.resolve(undefined) });
    hide(this, '_respond', null); hide(this, '_beantwortet', false);
    hide(this, 'handled', new Promise((ok) => hide(this, '_handledOk', ok)));
  }
  respondWith(p) {
    if (!this._offen) throw new DOMException('respondWith() darf nur waehrend des Ereignisses aufgerufen werden', 'InvalidStateError');
    if (this._beantwortet) throw new DOMException('respondWith() wurde schon aufgerufen', 'InvalidStateError');
    this._beantwortet = true; this._respond = Promise.resolve(p); this.waitUntil(this._respond.then(() => 0, () => 0));
  }
}
for (const [n, C] of [['ExtendableEvent', ExtendableEvent], ['InstallEvent', InstallEvent], ['ActivateEvent', ActivateEvent], ['ExtendableMessageEvent', ExtendableMessageEvent], ['FetchEvent', FetchEvent], ['SyncEvent', SyncEvent], ['PeriodicSyncEvent', PeriodicSyncEvent], ['PushEvent', PushEvent], ['PushMessageData', PushMessageData], ['NotificationEvent', NotificationEvent]]) exp(n, C);
const settle = async (ev) => { for (let i = 0; i < 50 && ev._p.length; i++) { const l = ev._p.splice(0); await Promise.all(l); } };
const rechtzeitig = (p, ms) => new Promise((ok, fail) => { const t = setTimeout(() => fail(new Error('Zeitgrenze')), ms); p.then(v => { clearTimeout(t); ok(v); }, e => { clearTimeout(t); fail(e); }); });
const sende = (ev) => { ev._offen = true; try { dispatch(G, ev); } finally { ev._offen = false; } };

/* ───────── ServiceWorker, Registrierung, Clients ───────── */
class ServiceWorker extends EventTarget {
  constructor() { super(); this.scriptURL = INFO2.scriptURL; this.state = INFO2.state; this.onstatechange = null; this.onerror = null; }
  postMessage() { throw new DOMException('Aus dem Service Worker an sich selbst: nicht unterstuetzt', 'InvalidStateError'); }
}
exp('ServiceWorker', ServiceWorker);
const meinSW = new ServiceWorker(); exp('serviceWorker', meinSW);
const SWEV = '\u0001swev', swSyncTags = new Set();
class SyncManager { register(tag) { tag = String(tag); if (swSyncTags.has(tag)) return Promise.resolve(); swSyncTags.add(tag); setTimeout(() => { swEreignis({ k: 'sync', tag, last: false }).then(() => swSyncTags.delete(tag)); }, 0); return Promise.resolve(); } getTags() { return Promise.resolve([...swSyncTags]); } }
class PeriodicSyncManager { register() { return Promise.reject(new DOMException('Permission denied.', 'NotAllowedError')); } getTags() { return Promise.resolve([]); } unregister() { return Promise.resolve(); } }
class PushManager {
  getSubscription() { return Promise.resolve(null); } permissionState() { return Promise.resolve('denied'); }
  subscribe() { return Promise.reject(new DOMException('Registration failed - permission denied', 'NotAllowedError')); }
  static get supportedContentEncodings() { return ['aes128gcm', 'aesgcm']; }
}
exp('SyncManager', SyncManager); exp('PeriodicSyncManager', PeriodicSyncManager); exp('PushManager', PushManager);
const syncMgr = new SyncManager(), psyncMgr = new PeriodicSyncManager(), pushMgr = new PushManager();
class ServiceWorkerRegistration extends EventTarget {
  constructor() { super(); this.scope = INFO2.scope; this.updateViaCache = 'imports'; this.navigationPreload = { enable: () => Promise.resolve(), disable: () => Promise.resolve(), setHeaderValue: () => Promise.resolve(), getState: () => Promise.resolve({ enabled: false, headerValue: 'true' }) }; this.onupdatefound = null; }
  get active() { return meinSW.state === 'activated' || meinSW.state === 'activating' ? meinSW : null; }
  get installing() { return meinSW.state === 'installing' ? meinSW : null; }
  get waiting() { return meinSW.state === 'installed' ? meinSW : null; }
  update() { return Promise.resolve(this); }
  unregister() { return Promise.resolve(D.swausl(0)); }
  get sync() { return syncMgr; } get periodicSync() { return psyncMgr; } get pushManager() { return pushMgr; }
  showNotification(t, o) { o = o || {}; try { D.swausl(1, { [SWEV]: 'shownotif', title: String(t), o: { body: o.body === undefined ? '' : String(o.body), tag: o.tag === undefined ? '' : String(o.tag), data: o.data, requireInteraction: !!o.requireInteraction } }); } catch (e) { return Promise.reject(e); } return Promise.resolve(); }
  getNotifications() { return Promise.resolve([]); }
}
exp('ServiceWorkerRegistration', ServiceWorkerRegistration);
exp('registration', new ServiceWorkerRegistration());
class Client {
  constructor(i) { hide(this, 'id', i.id); hide(this, 'url', i.url); hide(this, 'type', 'window'); hide(this, 'frameType', 'top-level'); hide(this, 'visibilityState', 'visible'); hide(this, 'focused', true); }
  postMessage(msg) { D.swausl(1, msg); }
  focus() { return Promise.resolve(this); }
  navigate() { return Promise.reject(new TypeError('Client.navigate() wird nicht unterstuetzt')); }
}
class WindowClient extends Client { }
exp('Client', Client); exp('WindowClient', WindowClient);
const clientsInfo = () => D.swausl(2) || [];
class Clients {
  get(id) { const i = clientsInfo().find(x => x.id === id); return Promise.resolve(i ? new WindowClient(i) : undefined); }
  matchAll(o) { const unk = !!(o && o.includeUncontrolled); return Promise.resolve(clientsInfo().filter(x => unk || x.controlled).map(i => new WindowClient(i))); }
  claim() { D.swausl(3); return Promise.resolve(); }
  openWindow() { return Promise.reject(new TypeError('Clients.openWindow() wird nicht unterstuetzt')); }
}
exp('Clients', Clients); exp('clients', new Clients());
exp('skipWaiting', function skipWaiting() { D.swausl(4); return Promise.resolve(); });

/* ───────── Zustellung von der C-Seite ───────── */
const fehler = (e) => { try { report(e); } catch (x) { } };
const respDaten = async (r) => {
  if (!(r instanceof Response)) throw new TypeError('respondWith() braucht eine Response');
  if (r.type === 'error') return { fehler: true };
  if (r.bodyUsed) throw new TypeError('Der Koerper der Antwort wurde bereits gelesen');
  r._nimm(); const buf = await r._voll();
  return { status: r.status, text: r.statusText || '', kopf: kopfText(r.headers), buf, url: r.url || '', typ: r.type || 'default', redirected: !!r.redirected };
};
/* markierte Nachrichten der Seite: sync, push, notificationclick, notificationclose, periodicsync */
const swEreignis = async (d) => {
  let ev;
  switch (d.k) {
    case 'sync': ev = new SyncEvent('sync', { tag: String(d.tag), lastChance: !!d.last }); break;
    case 'periodicsync': ev = new PeriodicSyncEvent('periodicsync', { tag: String(d.tag) }); break;
    case 'push': ev = new PushEvent('push', { data: d.data }); break;
    case 'notificationclick': case 'notificationclose': ev = new NotificationEvent(d.k, { notification: d.notification ? Object.assign({ close() { }, actions: [] }, d.notification) : null, action: d.action || '' }); break;
    default: return;
  }
  try { sende(ev); await rechtzeitig(settle(ev), 30000); } catch (e) { fehler(e); }
};
exp('__sw', async function (art, a, b, c) {
  if (art === 'state') { meinSW.state = a; const ev = new Event('statechange'); try { dispatch(meinSW, ev); } catch (e) { fehler(e); } return; }
  if (art === 'install' || art === 'activate') {
    const ev = art === 'install' ? new InstallEvent('install') : new ActivateEvent('activate');
    let ok = true;
    try { sende(ev); await rechtzeitig(settle(ev), 30000); } catch (e) { ok = false; fehler(e); }
    D.swausl(5, art, ok);
    return;
  }
  if (art === 'message') {
    if (a && typeof a === 'object' && SWEV in a) return swEreignis({ k: a[SWEV], ...a });
    const ev = new ExtendableMessageEvent('message', { data: a, origin: b && b.origin || '', source: b && b.id ? new WindowClient(b) : null });
    try { sende(ev); await rechtzeitig(settle(ev), 30000); } catch (e) { fehler(e); }
    return;
  }
  if (art === 'fetch') {
    /* a: Anfrage-Nummer, b: { url, method, headers: 'k: v\n', body: ArrayBuffer|null, mode, destination, credentials, clientId, resultingClientId, cache, redirect, referrer } */
    let rq;
    try {
      rq = new Request(b.url, { method: b.method, headers: parseKopf(b.headers), body: b.body && b.body.byteLength ? b.body : undefined, credentials: b.credentials || 'same-origin', redirect: b.redirect || 'follow', cache: b.cache || 'default' });
      rq.mode = b.mode || 'cors'; rq.destination = b.destination || ''; rq.referrer = b.referrer || '';
    } catch (e) { fehler(e); return D.swausl(6, a, 0); }
    const ev = new FetchEvent('fetch', { request: rq, clientId: b.clientId || '', resultingClientId: b.resultingClientId || '', cancelable: true });
    try { sende(ev); } catch (e) { fehler(e); return D.swausl(6, a, 0); }
    if (!ev._beantwortet) { ev._handledOk(); try { await rechtzeitig(settle(ev), 30000); } catch (e) { } return D.swausl(6, a, 0); }
    try {
      const r = await rechtzeitig(ev._respond, 30000);
      const d = await respDaten(r);
      ev._handledOk();
      if (d.fehler) D.swausl(6, a, 2); else D.swausl(6, a, 1, d.status, d.text, d.kopf, d.buf, d.url, d.typ, d.redirected);
    } catch (e) { fehler(e); ev._handledOk(); D.swausl(6, a, 2); }
    try { await rechtzeitig(settle(ev), 30000); } catch (e) { }
    return;
  }
});
exp('__fehler', report);
})
