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

//@@ABSCHNITTE@@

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
