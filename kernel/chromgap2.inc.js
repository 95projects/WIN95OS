// SPDX-License-Identifier: MPL-2.0
// Copyright (c) 2026 Quadrat
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
/* ───────── Chromium-Gegenstuecke, Etappe 2: Clipboard, History, Navigation API, Trusted Types ───────── */
{
const neu = (n, c) => { if (!(n in G)) exp(n, c); return G[n]; };
const spaet = f => { Promise.resolve().then(f); };
const dex = (m, n) => new DOMException(m, n);
const AKTIV_MS = 5000;
const aktiv = () => D.now() - aktZeit < AKTIV_MS;
/* --- DataTransfer (klein) --- */
class DataTransferItem { constructor() { illegal(); } }
class DataTransferItemList { constructor() { illegal(); } }
class DataTransfer {
  constructor() { this._d = new Map(); this.dropEffect = 'none'; this.effectAllowed = 'none'; this.files = []; }
  get types() { return Array.from(this._d.keys()); }
  get items() { const self = this, l = Object.create(DataTransferItemList.prototype); l.length = this._d.size; l.add = (d, t) => { self.setData(t, d); }; l.clear = () => self.clearData(); return l; }
  setData(t, v) { this._d.set(S(t).toLowerCase(), S(v)); } getData(t) { t = S(t).toLowerCase(); if (t === 'text') t = 'text/plain'; return this._d.has(t) ? this._d.get(t) : ''; }
  clearData(t) { if (t === undefined) this._d.clear(); else this._d.delete(S(t).toLowerCase()); } setDragImage() { }
}
neu('DataTransfer', DataTransfer); neu('DataTransferItem', DataTransferItem); neu('DataTransferItemList', DataTransferItemList);
/* --- navigator.userActivation --- */
{
  const ua = Object.create(neu('UserActivation', class UserActivation { constructor() { illegal(); } }).prototype);
  Object.defineProperties(ua, { isActive: { get: aktiv, enumerable: true }, hasBeenActive: { get: () => aktZeit > -1e8, enumerable: true } });
  try { Object.defineProperty(G.navigator, 'userActivation', { value: ua, configurable: true, enumerable: false }); } catch (e) { }
}
/* --- Textauswahl in Eingabefeldern (JS-Ebene: selectionStart/End, setSelectionRange, select, setRangeText) --- */
{
  const SEL = new WeakMap();
  const textfeld = el => { const t = D.tag(el); if (t === 'textarea') return true; if (t !== 'input') return false; const ty = (D.attr(el, 'type') || 'text').toLowerCase(); return /^(text|search|url|tel|password|)$/.test(ty); };
  const wert = el => S(el.value);
  const holen = el => { let o = SEL.get(el); const n = wert(el).length; if (!o) { o = { s: n, e: n, d: 'none', len: n }; SEL.set(el, o); } else if (o.len !== n) { o.s = o.e = n; o.len = n; }   /* Wertaenderung setzt den Cursor ans Ende (wie Chromium) */ return o; };
  const ordne = (el, s, e, d) => { const o = holen(el), n = wert(el).length; s = Math.min(Math.max(s >>> 0, 0), n); e = Math.min(Math.max(e >>> 0, 0), n); if (e < s) s = e; o.s = s; o.e = e; o.d = d || 'none'; };
  const eigen = {
    get selectionStart() { return textfeld(this) ? holen(this).s : null; },
    set selectionStart(v) { if (!textfeld(this)) throw dex('The input element\'s type does not support selection.', 'InvalidStateError'); const o = holen(this); ordne(this, v, Math.max(o.e, v >>> 0), o.d); },
    get selectionEnd() { return textfeld(this) ? holen(this).e : null; },
    set selectionEnd(v) { if (!textfeld(this)) throw dex('The input element\'s type does not support selection.', 'InvalidStateError'); const o = holen(this); ordne(this, o.s, v, o.d); },
    get selectionDirection() { return textfeld(this) ? holen(this).d : null; },
    set selectionDirection(v) { if (textfeld(this)) holen(this).d = S(v); },
    setSelectionRange(s, e, d) { if (!textfeld(this)) throw dex('Failed to execute \'setSelectionRange\' on \'HTMLInputElement\': The input element\'s type (\'' + (D.attr(this, 'type') || 'text') + '\') does not support selection.', 'InvalidStateError'); ordne(this, s, e, d); },
    select() { if (textfeld(this)) ordne(this, 0, wert(this).length, 'none'); },
    setRangeText(t, s, e, mode) {
      if (!textfeld(this)) throw dex('The input element\'s type does not support selection.', 'InvalidStateError');
      t = S(t); const o = holen(this), v = wert(this);
      if (s === undefined) { s = o.s; e = o.e; } else { s = Math.min(s >>> 0, v.length); e = Math.min(e >>> 0, v.length); if (s > e) throw dex('The value provided (' + s + ') is not less than or equal to the end', 'IndexSizeError'); }
      const alteSel = [o.s, o.e];
      this.value = v.slice(0, s) + t + v.slice(e);
      const neuEnde = s + t.length, p = holen(this); mode = mode || 'preserve';
      if (mode === 'select') { p.s = s; p.e = neuEnde; } else if (mode === 'start') { p.s = p.e = s; } else if (mode === 'end') { p.s = p.e = neuEnde; }
      else { const d = t.length - (e - s); const f = x => x >= e ? x + d : (x > s ? s : x); p.s = Math.min(f(alteSel[0]), wert(this).length); p.e = Math.min(f(alteSel[1]), wert(this).length); }
      p.len = wert(this).length;
    },
  };
  for (const t of ['input', 'textarea']) if (tagKlassen[t]) defs(tagKlassen[t], eigen);
}
/* --- Clipboard (System-Zwischenablage: nur Text; Zugriff nur kurz nach einer Nutzeraktion) --- */
const textVon = async (blob) => (typeof blob === 'string') ? blob : await blob.text();
const htmlZuText = h => { try { const d = new DOMParser().parseFromString(S(h), 'text/html'); return (d.body && d.body.textContent) || ''; } catch (e) { return S(h).replace(/<[^>]*>/g, ''); } };
class ClipboardItem {
  constructor(items, o) {
    if (!items || typeof items !== 'object' || !Object.keys(items).length) throw new TypeError('Failed to construct \'ClipboardItem\': At least one entry required');
    this._i = {}; for (const k of Object.keys(items)) this._i[S(k).toLowerCase()] = items[k];
    this.presentationStyle = (o && o.presentationStyle) || 'unspecified';
  }
  get types() { return Object.keys(this._i); }
  async getType(t) { t = S(t).toLowerCase(); if (!(t in this._i)) throw dex('The type was not found', 'NotFoundError'); const v = await this._i[t]; return typeof v === 'string' ? new Blob([v], { type: t }) : v; }
  static supports(t) { return ['text/plain', 'text/html'].includes(S(t).toLowerCase()); }
}
G.ClipboardItem = undefined; delete G.ClipboardItem; exp('ClipboardItem', ClipboardItem);
const kopieren = (t) => { D.zwsetzen(S(t)); };
class Clipboard extends EventTarget {
  constructor() { illegal(); }
  async writeText(t) { if (!aktiv()) throw dex('Write permission denied.', 'NotAllowedError'); kopieren(t); }
  async readText() { if (!aktiv()) throw dex('Read permission denied.', 'NotAllowedError'); return D.zwlesen() || ''; }
  async write(items) {
    if (!aktiv()) throw dex('Write permission denied.', 'NotAllowedError');
    const it = Array.from(items || []); if (it.length !== 1) throw dex('Support for multiple ClipboardItems is not implemented.', 'NotAllowedError');
    const ci = it[0], ts = ci.types;
    if (ts.includes('text/plain')) kopieren(await textVon(await ci.getType('text/plain')));
    else if (ts.includes('text/html')) kopieren(htmlZuText(await textVon(await ci.getType('text/html'))));
    else throw dex('Type ' + ts[0] + ' does not match the blob\'s type', 'NotAllowedError');
  }
  async read() {
    if (!aktiv()) throw dex('Read permission denied.', 'NotAllowedError');
    const t = D.zwlesen(); return t ? [new ClipboardItem({ 'text/plain': new Blob([t], { type: 'text/plain' }) })] : [];
  }
}
{
  const c = Object.create(Clipboard.prototype);
  exp('Clipboard', Clipboard);
  try { Object.defineProperty(G.navigator, 'clipboard', { value: c, configurable: true, enumerable: false, writable: true }); } catch (e) { }
}
/* document.execCommand('copy' | 'cut'): markierten Text kopieren; 'copy'/'cut'-Handler duerfen per clipboardData.setData eigenen Text liefern */
{
  const markiert = () => {
    const a = document.activeElement;
    if (a && typeof a.selectionStart === 'number' && a.selectionEnd > a.selectionStart && typeof a.value === 'string') return { text: a.value.slice(a.selectionStart, a.selectionEnd), feld: a };
    try { const s = G.getSelection && G.getSelection(); return { text: s ? s.toString() : '', feld: null }; } catch (e) { return { text: '', feld: null }; }
  };
  const alt = Document.prototype.execCommand;
  defs(Document.prototype, {
    execCommand(cmd, ui, val) {
      const c = S(cmd).toLowerCase();
      if (c !== 'copy' && c !== 'cut') return alt ? alt.call(this, cmd, ui, val) : false;
      if (!aktiv()) return false;
      const m = markiert(), dt = new DataTransfer(), ziel = document.activeElement || document.body;
      const ev = new ClipboardEvent(c, { bubbles: true, cancelable: true, clipboardData: dt });
      const zugelassen = ziel.dispatchEvent(ev);
      if (!zugelassen && dt._d.size) { kopieren(dt.getData('text/plain') || htmlZuText(dt.getData('text/html'))); return true; }
      if (!zugelassen) return true;
      if (!m.text) return false;
      kopieren(m.text);
      if (c === 'cut' && m.feld && !m.feld.readOnly) { const f = m.feld, s = f.selectionStart; f.value = f.value.slice(0, s) + f.value.slice(f.selectionEnd); try { f.setSelectionRange(s, s); } catch (e) { } }
      return true;
    },
    queryCommandSupported(c) { c = S(c).toLowerCase(); return c === 'copy' || c === 'cut'; },
    queryCommandEnabled(c) { c = S(c).toLowerCase(); return (c === 'copy' || c === 'cut') && aktiv(); },
  });
}
/* --- History: echte Eintraege im Dokument (back/forward/go, popstate, hashchange) --- */
let zaehler = 0;
const schl = () => 'w95-' + (++zaehler) + '-' + Math.floor(Math.random() * 1e9).toString(36);
const H = { e: [{ url: aktuelleUrl, state: null, nstate: undefined, key: schl(), id: schl() }], i: 0 };
const klon = v => { if (v === undefined || v === null) return v; try { return G.structuredClone(v); } catch (e) { throw dex('The object can not be cloned.', 'DataCloneError'); } };
const gleicheHerkunft2 = u => { try { return new URL(u).origin === new URL(aktuelleUrl).origin; } catch (e) { return false; } };
const ohneHash = u => { const k = S(u).indexOf('#'); return k < 0 ? S(u) : S(u).slice(0, k); };
const hashVon = u => { const k = S(u).indexOf('#'); return k < 0 || k === S(u).length - 1 ? '' : S(u).slice(k); };
const zumAnker = u => { u = S(u); const k = u.indexOf('#'); if (k < 0) return; let id = u.slice(k + 1); try { id = decodeURIComponent(id); } catch (e) { } D.anker(u, id); };   /* die Seite springt nativ zum Element (leer = Seitenanfang) */
/* Navigation API-Zustand */
const nav = { transition: null, schwebend: 0 };
let navObj = null;
const eintragObj = new WeakMap();
const eintrag = e => { let o = eintragObj.get(e); if (!o) { o = Object.create(NavigationHistoryEntry.prototype); eintragObj.set(e, o); o._e = e; } return o; };
class NavigationHistoryEntry extends EventTarget {
  constructor() { illegal(); }
  get url() { return this._e.url; } get key() { return this._e.key; } get id() { return this._e.id; }
  get index() { return H.e.indexOf(this._e); } get sameDocument() { return true; }
  getState() { return klon(this._e.nstate); }
}
class NavigationDestination { constructor() { illegal(); } getState() { return klon(this._st); } }
class NavigationTransition { constructor() { illegal(); } }
class NavigationActivation { constructor() { illegal(); } }
class NavigationCurrentEntryChangeEvent extends Event { constructor(t, o) { super(t, o); o = o || {}; initFelder(this, o, { navigationType: null, from: null }); } }
class NavigateEvent extends Event {
  constructor(t, o) { super(t, o); o = o || {}; initFelder(this, o, { navigationType: 'push', destination: null, canIntercept: false, userInitiated: false, hashChange: false, signal: null, formData: null, downloadRequest: null, info: undefined, hasUAVisualTransition: false, sourceElement: null }); hide(this, '_h', []); hide(this, '_fertig', false); }
  intercept(o) { if (!this.canIntercept) throw dex('A navigation with URL \'' + this.destination.url + '\' cannot be intercepted by a navigation event in this document.', 'SecurityError'); if (this._fertig) throw dex('intercept() may only be called while the navigate event is being dispatched.', 'InvalidStateError'); if (!this.defaultPrevented || true) this._h.push(o && o.handler ? o.handler : null); this._abgefangen = true; }
  scroll() { zumAnker(this.destination.url); }
}
const nEreignis = (ziel, ev) => { try { ziel.dispatchEvent(ev); } catch (e) { report(e); } const f = ziel['on' + ev.type]; if (typeof f === 'function') { try { f.call(ziel, ev); } catch (e) { report(e); } } };
const NavigationBase = class Navigation extends EventTarget {
  constructor() { illegal(); }
  get currentEntry() { return eintrag(H.e[H.i]); }
  entries() { return H.e.map(eintrag); }
  get transition() { return nav.transition; }
  get canGoBack() { return H.i > 0; } get canGoForward() { return H.i < H.e.length - 1; }
  get activation() { return null; }
  updateCurrentEntry(o) { H.e[H.i].nstate = klon(o && o.state); nEreignis(this, new NavigationCurrentEntryChangeEvent('currententrychange', { navigationType: null, from: this.currentEntry })); }
  navigate(url, o) { o = o || {}; let ziel; try { ziel = new URL(S(url), aktuelleUrl).href; } catch (e) { throw dex('Invalid URL', 'SyntaxError'); } return navigiere(o.history === 'replace' ? 'replace' : 'push', ziel, o, true); }
  reload(o) { o = o || {}; return navigiere('reload', aktuelleUrl, o, true); }
  traverseTo(key, o) { const i = H.e.findIndex(e => e.key === S(key)); if (i < 0) return fehlerErg(dex('Invalid key', 'InvalidStateError')); return navigiere('traverse', H.e[i].url, o || {}, true, i); }
  back(o) { if (H.i <= 0) return fehlerErg(dex('Cannot go back', 'InvalidStateError')); return navigiere('traverse', H.e[H.i - 1].url, o || {}, true, H.i - 1); }
  forward(o) { if (H.i >= H.e.length - 1) return fehlerErg(dex('Cannot go forward', 'InvalidStateError')); return navigiere('traverse', H.e[H.i + 1].url, o || {}, true, H.i + 1); }
};
for (const n of ['navigate', 'navigatesuccess', 'navigateerror', 'currententrychange']) {
  const k = '_on' + n; Object.defineProperty(NavigationBase.prototype, 'on' + n, { configurable: true, get() { return this[k] || null; }, set(f) { Object.defineProperty(this, k, { value: typeof f === 'function' ? f : null, writable: true, configurable: true, enumerable: false }); } });
}
/* Wirkung der 'onX'-Eigenschaft ueber nEreignis (nicht doppelt ueber addEventListener) */
const fehlerErg = e => { const p = Promise.reject(e); p.catch(() => { }); const q = Promise.reject(e); q.catch(() => { }); return { committed: p, finished: q }; };
const festlegen = (art, url, i, nstate, info) => {
  const von = H.e[H.i];
  if (art === 'push') { H.e.length = H.i + 1; H.e.push({ url, state: null, nstate, key: schl(), id: schl() }); H.i = H.e.length - 1; }
  else if (art === 'replace') { const e = H.e[H.i]; e.url = url; e.id = schl(); if (nstate !== undefined) e.nstate = nstate; }
  else if (art === 'traverse') { H.i = i; }
  const alt = aktuelleUrl; aktuelleUrl = url;
  return { von, alt };
};
/* eine Navigation durchfuehren: navigate-Ereignis, ggf. abfangen, Eintraege/URL festlegen, Handler abwarten */
const navigiere = (art, url, o, benutzer, idx, nurHistory) => {
  o = o || {};
  const alt = aktuelleUrl, hash = ohneHash(url) === ohneHash(alt) && url !== alt && art !== 'reload';
  const abbruch = new AbortController();
  const dest = Object.create(NavigationDestination.prototype);
  Object.assign(dest, { url, key: art === 'traverse' ? H.e[idx].key : '', id: art === 'traverse' ? H.e[idx].id : '', index: art === 'traverse' ? idx : -1, sameDocument: hash || art === 'traverse' }); dest._st = art === 'traverse' ? H.e[idx].nstate : klon(o.state);
    const ev = new NavigateEvent('navigate', { cancelable: !nurHistory && art !== 'traverse' || (!nurHistory && art === 'traverse'), bubbles: false, navigationType: art, destination: dest, canIntercept: gleicheHerkunft2(url), userInitiated: false, hashChange: hash, signal: abbruch.signal, info: o.info });
  let cok, cno, fok, fno; const committed = new Promise((a, b) => { cok = a; cno = b; }), finished = new Promise((a, b) => { fok = a; fno = b; });
  committed.catch(() => { }); finished.catch(() => { });
  nEreignis(navObj, ev);
  ev._fertig = true;
  if (ev.defaultPrevented && !nurHistory) { const e = dex('Navigation was aborted', 'AbortError'); abbruch.abort(e); cno(e); fno(e); return { committed, finished }; }
  const abgefangen = !!ev._abgefangen;
  if (!abgefangen && !hash && art !== 'traverse' && !nurHistory) {   /* normale Dokument-Navigation: die Seite wird neu geladen */
    if (art === 'reload') D.nav(aktuelleUrl); else D.nav(url);
    return { committed, finished };
  }
  const f = festlegen(art === 'reload' ? 'replace' : art, art === 'reload' ? alt : url, idx, art === 'traverse' ? undefined : klon(o.state), o.info);
  const gleich = nav.transition;
  nEreignis(navObj, new NavigationCurrentEntryChangeEvent('currententrychange', { navigationType: art, from: eintrag(f.von) }));
  if (art === 'traverse') { const n = H.e[H.i]; spaet(() => { G.dispatchEvent(new PopStateEvent('popstate', { state: n.state })); if (hashVon(alt) !== hashVon(url)) G.dispatchEvent(new HashChangeEvent('hashchange', { oldURL: alt, newURL: url })); }); }
  else if (hash) spaet(() => G.dispatchEvent(new HashChangeEvent('hashchange', { oldURL: alt, newURL: url })));
  cok(eintrag(H.e[H.i]));
  if (abgefangen) {
    const t = Object.create(NavigationTransition.prototype); t.navigationType = art; t.from = eintrag(f.von); t.finished = finished; nav.transition = t;
  }
  Promise.all(ev._h.map(h => h ? Promise.resolve().then(() => h()) : undefined)).then(() => {
    if (nav.transition && abgefangen) nav.transition = null;
    if (abgefangen) { nEreignis(navObj, new Event('navigatesuccess')); } fok(eintrag(H.e[H.i]));
  }, err => {
    if (nav.transition && abgefangen) nav.transition = null;
    const ee = new ErrorEvent('navigateerror', { error: err, message: err && err.message || '' }); nEreignis(navObj, ee); fno(err);
  });
  return { committed, finished };
};
navObj = Object.create(NavigationBase.prototype);
neu('Navigation', NavigationBase); neu('NavigationHistoryEntry', NavigationHistoryEntry); neu('NavigationDestination', NavigationDestination); neu('NavigationTransition', NavigationTransition); neu('NavigationActivation', NavigationActivation);
neu('NavigateEvent', NavigateEvent); neu('NavigationCurrentEntryChangeEvent', NavigationCurrentEntryChangeEvent);
Object.defineProperty(G, 'navigation', { get() { return navObj; }, configurable: true, enumerable: false });
/* history-Objekt */
{
  class History { constructor() { illegal(); } }
  const abs = u => { let r; try { r = new URL(S(u), aktuelleUrl); } catch (e) { throw dex('Failed to execute \'pushState\' on \'History\': A history state object with URL \'' + S(u) + '\' cannot be created.', 'SecurityError'); } if (r.origin !== new URL(aktuelleUrl).origin && r.protocol !== 'file:' && new URL(aktuelleUrl).protocol !== 'file:') throw dex('Failed to execute \'pushState\' on \'History\': A history state object with URL \'' + r.href + '\' cannot be created in a document with origin \'' + new URL(aktuelleUrl).origin + '\' and URL \'' + aktuelleUrl + '\'.', 'SecurityError'); return r.href; };
  const setz = (art, s, u) => {
    const st = klon(s); const url = u == null ? aktuelleUrl : abs(u);
    const e0 = H.e[H.i];
    if (art === 'push' && url === aktuelleUrl && false) art = 'replace';
    const ev = new NavigateEvent('navigate', { cancelable: false, navigationType: art, destination: Object.assign(Object.create(NavigationDestination.prototype), { url, key: '', id: '', index: -1, sameDocument: true, _st: undefined }), canIntercept: true, hashChange: false, signal: new AbortController().signal });
    nEreignis(navObj, ev); ev._fertig = true;
    const f = festlegen(art, url, 0, undefined);
    H.e[H.i].state = st;
    if (art === 'push') H.e[H.i].nstate = undefined;
    nEreignis(navObj, new NavigationCurrentEntryChangeEvent('currententrychange', { navigationType: art, from: eintrag(f.von) }));
    if (ev._h.length) Promise.all(ev._h.map(h => h ? Promise.resolve().then(() => h()) : 0)).then(() => nEreignis(navObj, new Event('navigatesuccess')), err => nEreignis(navObj, new ErrorEvent('navigateerror', { error: err, message: err && err.message || '' })));
  };
  const hi = Object.create(History.prototype);
  defs(History.prototype, {
    get length() { return H.e.length; },
    get state() { return klon(H.e[H.i].state === undefined ? null : H.e[H.i].state); },
    get scrollRestoration() { return nav.sr || 'auto'; }, set scrollRestoration(v) { v = S(v); if (v === 'auto' || v === 'manual') nav.sr = v; },
    pushState(s, t, u) { setz('push', s, u); }, replaceState(s, t, u) { setz('replace', s, u); },
    go(n) { n = n | 0; if (n === 0) { D.nav(aktuelleUrl); return; } const i = H.i + n; if (i < 0 || i >= H.e.length) return; spaet(() => navigiere('traverse', H.e[i].url, {}, false, i, true)); },
    back() { this.go(-1); }, forward() { this.go(1); },
  });
  exp('History', History);
  Object.defineProperty(G, 'history', { get() { return hi; }, configurable: true, enumerable: false });
}
/* location.hash und gleichwertige Aenderungen nur am Fragment bleiben im Dokument (hashchange, Eintrag, Sprung zum Anker) */
{
  const alt = Object.getOwnPropertyDescriptor(Location.prototype, 'hash');
  Object.defineProperty(Location.prototype, 'hash', { configurable: true, enumerable: true, get: alt.get, set(v) {
    const u = this._u(); if (!u) return; const vorher = u.href; u.hash = v; if (u.href === vorher) return;
    navigiere('push', u.href, {}, false, 0, true); zumAnker(u.href);
  } });
  /* href/assign/replace/window.location/document.location: nur das Fragment geaendert = im Dokument bleiben (kein Neuladen) */
  const gleicheSeite = u => u.indexOf('#') >= 0 && ohneHash(u) === ohneHash(aktuelleUrl);
  const locNav = (v, art) => { const u = aufloesen(v); if (gleicheSeite(u)) { if (u !== aktuelleUrl) navigiere(art, u, {}, false, 0, false); zumAnker(u); } else D.nav(u); };
  const ha = Object.getOwnPropertyDescriptor(Location.prototype, 'href');
  Object.defineProperty(Location.prototype, 'href', { configurable: true, enumerable: true, get: ha.get, set(v) { locNav(v, 'push'); } });
  for (const [n, art] of [['assign', 'push'], ['replace', 'replace']]) Object.defineProperty(Location.prototype, n, { configurable: true, writable: true, enumerable: true, value: function (u) { locNav(u, art); } });
  Object.defineProperty(G, 'location', { get() { return location; }, set(v) { locNav(v, 'push'); }, configurable: true });
  const dl = Object.getOwnPropertyDescriptor(HTMLDocument.prototype, 'location');
  if (dl) Object.defineProperty(HTMLDocument.prototype, 'location', { configurable: true, enumerable: dl.enumerable, get: dl.get, set(v) { locNav(v, 'push'); } });
  /* Aufruf vom Browser (Klick auf Anker-Verweis, Zurueck/Vor): Eintrag/Adresse im Dokument festlegen, hashchange ausloesen */
  exp('__hashnav', function (url, art) { url = S(url); if (!gleicheSeite(url) && url !== aktuelleUrl) return false; if (url !== aktuelleUrl) navigiere(art === 'replace' ? 'replace' : 'push', url, {}, false, 0, false); return true; });
}
/* --- Trusted Types --- */
{
  const mk = (n) => { const c = { [n]: class { constructor() { illegal(); } toString() { return this._s; } toJSON() { return this._s; } } }[n]; return c; };
  const TH = mk('TrustedHTML'), TS = mk('TrustedScript'), TU = mk('TrustedScriptURL');
  const make = (C, s) => { const o = Object.create(C.prototype); Object.defineProperty(o, '_s', { value: S(s), enumerable: false }); return o; };
  class TrustedTypePolicy { constructor() { illegal(); } }
  class TrustedTypePolicyFactory {
    constructor() { illegal(); }
    createPolicy(name, rules) {
      name = S(name);
      if (this._n.has(name) && name !== 'default' && false) throw new TypeError('Policy with name "' + name + '" already exists.');
      if (name === 'default' && this._d) throw new TypeError('Policy with name "default" already exists.');
      const p = Object.create(TrustedTypePolicy.prototype); rules = rules || {};
      Object.defineProperty(p, 'name', { value: name, enumerable: true });
      const mkf = (key, C) => function (input, ...args) { const f = rules[key]; if (typeof f !== 'function') throw new TypeError('Policy "' + name + '" does not have a callback for \'' + key.replace('create', '') + '\'.'); const r = f(S(input), ...args); return make(C, r == null ? '' : r); };
      Object.defineProperties(p, { createHTML: { value: mkf('createHTML', TH) }, createScript: { value: mkf('createScript', TS) }, createScriptURL: { value: mkf('createScriptURL', TU) } });
      this._n.add(name); if (name === 'default') this._d = p;
      return p;
    }
    isHTML(v) { return v instanceof TH; } isScript(v) { return v instanceof TS; } isScriptURL(v) { return v instanceof TU; }
    get emptyHTML() { return make(TH, ''); } get emptyScript() { return make(TS, ''); }
    get defaultPolicy() { return this._d || null; }
    getAttributeType(tag, attr, ens, ans) {
      tag = S(tag).toLowerCase(); attr = S(attr).toLowerCase();
      if (/^on/.test(attr)) return 'TrustedScript';
      if (attr === 'src' && tag === 'script') return 'TrustedScriptURL';
      if (attr === 'srcdoc' && tag === 'iframe') return 'TrustedHTML';
      return null;
    }
    getPropertyType(tag, prop, ns) {
      tag = S(tag).toLowerCase(); prop = S(prop);
      if (prop === 'innerHTML' || prop === 'outerHTML') return 'TrustedHTML';
      if (tag === 'iframe' && prop === 'srcdoc') return 'TrustedHTML';
      if (tag === 'script' && (prop === 'src')) return 'TrustedScriptURL';
      if (tag === 'script' && (prop === 'text' || prop === 'textContent' || prop === 'innerText')) return 'TrustedScript';
      return null;
    }
    getTypeMapping() { return {}; }
  }
  const f = Object.create(TrustedTypePolicyFactory.prototype); Object.defineProperty(f, '_n', { value: new Set() });
  neu('TrustedHTML', TH); neu('TrustedScript', TS); neu('TrustedScriptURL', TU); neu('TrustedTypePolicy', TrustedTypePolicy); neu('TrustedTypePolicyFactory', TrustedTypePolicyFactory);
  Object.defineProperty(G, 'trustedTypes', { value: f, configurable: true, enumerable: false });
}
}
