// SPDX-License-Identifier: MPL-2.0
// Copyright (c) 2026 Quadrat
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
(function (D, G) {
'use strict';
/*
 * JavaScript-Vorspann der Web Worker (DedicatedWorkerGlobalScope). Die Abschnitte zwischen den Markierungen sind aus dem Vorspann der Seite
 * uebernommen (tools/mkworker.py): Ereignisse, Zeitgeber, URL, Kodierung, Blob/Headers/Request/Response, Streams. Dazu kommt, was nur im Worker gilt:
 * postMessage zur Seite, onmessage, importScripts (aus vorab geladenen Quellen), close, fetch ueber die Seite (die Seite ruft ab und schickt die Antwort).
 * NICHT vorhanden im Worker: DOM, XMLHttpRequest, WebSocket/EventSource, localStorage, IndexedDB.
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

/* ───────── Worker-Umgebung ───────── */
try { Object.setPrototypeOf(G, EventTarget.prototype); } catch (e) { }
for (const k of ['self', 'globalThis']) exp(k, G);
for (const k of ['addEventListener', 'removeEventListener', 'dispatchEvent']) exp(k, (...a) => EventTarget.prototype[k].apply(G, a));
class WorkerLocation {
  constructor(h) { const u = new URL(h); for (const k of ['href', 'origin', 'protocol', 'host', 'hostname', 'port', 'pathname', 'search', 'hash']) Object.defineProperty(this, k, { value: u[k], enumerable: true }); }
  toString() { return this.href; }
}
const location = new WorkerLocation(INFO[0] || 'about:blank');
exp('location', location); exp('WorkerLocation', WorkerLocation);
exp('name', INFO[1] || ''); exp('origin', location.origin); exp('isSecureContext', G.__sicher ? G.__sicher(location.href) : location.protocol === 'https:'); exp('crossOriginIsolated', false);
class WorkerGlobalScope extends EventTarget { constructor() { illegal(); } }
exp('WorkerGlobalScope', WorkerGlobalScope); exp('DedicatedWorkerGlobalScope', class DedicatedWorkerGlobalScope extends WorkerGlobalScope { constructor() { illegal(); } });
exp('navigator', { userAgent: 'Mozilla/5.0 (Win95OS) Win95OS-Browser/3.0', appName: 'Netscape', appVersion: '5.0 (Win95OS)', language: 'de', languages: ['de'], platform: 'Win95OS', hardwareConcurrency: 1, onLine: true, webdriver: false });
exp('performance', { now: () => D.now(), timeOrigin: D.wall(), mark() { }, measure() { }, getEntries: () => [], getEntriesByName: () => [], getEntriesByType: () => [], clearMarks() { }, clearMeasures() { }, toJSON() { return {}; } });
exp('postMessage', function postMessage(m, t) { D.post(m); });
exp('close', function close() { D.close(); });
exp('importScripts', function importScripts(...urls) {
  for (const u of urls) {
    const abs = aufloesen(u), src = D.importe(abs);
    if (src === null) throw new DOMException('importScripts: ' + abs + ' wurde nicht vorab geladen (nur Adressen, die als Zeichenkette im Skript stehen, werden vorab geladen)', 'NetworkError');
    (0, eval)(src + '\n//# sourceURL=' + abs);
  }
});
/* fetch ueber die Seite */
let fNr = 0; const fWarte = new Map();
exp('fetch', function fetch(input, init) {
  return new Promise((ok, fail) => {
    let rq; try { rq = new Request(input, init); } catch (e) { return fail(e); }
    let b; try { b = toBuf(rq._body); } catch (e) { return fail(e); }
    const kopf = []; rq.headers.forEach((v, k) => kopf.push([k, v]));
    if (b.ct && !rq.headers.has('content-type')) kopf.push(['content-type', b.ct]);
    const id = ++fNr; fWarte.set(id, { ok, fail, rq });
    const sig = rq.signal; if (sig) { if (sig.aborted) { fWarte.delete(id); return fail(sig.reason); } sig.addEventListener('abort', () => { if (fWarte.delete(id)) { fail(sig.reason); D.post({ __w95: 'fetch-abbruch', id }); } }); }
    D.post({ __w95: 'fetch', id, url: rq.url, method: rq.method, headers: kopf, body: b.buf || null, credentials: rq.credentials });
  });
});
function fetchAntwort(d) {
  const w = fWarte.get(d.id); if (!w) return; fWarte.delete(d.id);
  if (d.fehler) return w.fail(new TypeError(d.fehler));
  const r = new Response(d.buf, { status: d.status, statusText: d.statusText, headers: d.headers });
  r.url = d.url || w.rq.url; r.redirected = !!d.url && d.url !== w.rq.url; r.type = 'basic'; w.ok(r);
}
exp('__nachricht', function (data) {
  if (data && typeof data === 'object' && data.__w95 === 'fetch-antwort') return fetchAntwort(data);
  const ev = new MessageEvent('message', { data, origin: location.origin }); dispatch(G, ev);
});
exp('__fehler', report);
})
