// SPDX-License-Identifier: MPL-2.0
// Copyright (c) 2026 Quadrat
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
// Service Worker fuer sw1.html
var VERSION = 'v1';
self.addEventListener('install', function (e) {
  e.waitUntil(caches.open('sw-' + VERSION).then(function (c) { return c.addAll(['sw_data.json']); }).then(function () { return self.skipWaiting(); }));
});
self.addEventListener('activate', function (e) { e.waitUntil(self.clients.claim()); });
self.addEventListener('fetch', function (e) {
  var url = new URL(e.request.url);
  if (url.pathname === '/sw_virtual.txt') { e.respondWith(new Response('virtuell vom SW', { status: 200, headers: { 'content-type': 'text/plain', 'x-sw': VERSION } })); return; }
  if (url.pathname === '/sw_data.json') { e.respondWith(caches.match(e.request).then(function (r) { return r || fetch(e.request); })); return; }
  if (url.pathname === '/zaehler') { e.respondWith(fetch(e.request).then(function (r) { return r.text().then(function (t) { return new Response('SW(' + t + ')', { headers: { 'content-type': 'text/plain' } }); }); })); return; }
  if (url.pathname === '/sw_fehler') { e.respondWith(Promise.reject(new Error('absichtlich'))); return; }
});
self.addEventListener('message', function (e) {
  if (e.data === 'ping') { e.source.postMessage({ pong: true, version: VERSION, clients: 1 }); return; }
  e.source.postMessage({ echo: e.data, version: VERSION });
});
