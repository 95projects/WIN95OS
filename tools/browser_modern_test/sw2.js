// SPDX-License-Identifier: MPL-2.0
// Copyright (c) 2026 Quadrat
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
// Service Worker fuer sw2.html: beantwortet Seitenaufruf und Unterressourcen selbst
self.addEventListener('install', function () { self.skipWaiting(); });
self.addEventListener('activate', function (e) { e.waitUntil(self.clients.claim()); });
var PNG = "iVBORw0KGgoAAAANSUhEUgAAABgAAAAYCAIAAABvFaqvAAAAIElEQVR4nGP4z8BAFUQdU0YNGjVo1KBRg0YNGjWIIgQABMo93z5bbNQAAAAASUVORK5CYII=";
function bytes(b64) { var s = atob(b64), u = new Uint8Array(s.length); for (var i = 0; i < s.length; i++) u[i] = s.charCodeAt(i); return u; }
self.addEventListener('fetch', function (e) {
  var u = new URL(e.request.url);
  if (u.pathname === '/sw2_nav.html') {
    e.respondWith(new Response('<!doctype html><html><head><meta charset="utf-8"><title>SW-Seite</title><link rel="stylesheet" href="/sw2_virtual.css"></head><body><h3>Seite vom Service Worker</h3><div id="box">box (CSS vom SW: rot)</div><img id="im" src="/sw2_virtual.png"><div id="r">Skript noch nicht gelaufen</div><script src="/sw2_virtual.js"><\/script></body></html>', { headers: { 'content-type': 'text/html; charset=utf-8', 'x-sw': 'nav' } }));
  } else if (u.pathname === '/sw2_virtual.css') {
    e.respondWith(new Response('#box { background: #ff0000; color: #ffffff; padding: 6px; width: 300px; }', { headers: { 'content-type': 'text/css' } }));
  } else if (u.pathname === '/sw2_virtual.js') {
    e.respondWith(new Response("var bx = document.getElementById('box'); document.getElementById('r').textContent = 'JS vom SW: ok; Hintergrund=' + getComputedStyle(bx).backgroundColor + '; controller=' + !!navigator.serviceWorker.controller + '; imgW=' + document.getElementById('im').naturalWidth;", { headers: { 'content-type': 'text/javascript' } }));
  } else if (u.pathname === '/sw2_virtual.png') {
    e.respondWith(new Response(bytes(PNG), { headers: { 'content-type': 'image/png' } }));
  } else if (u.pathname === '/sw2_weiter.html') {
    e.respondWith(Response.redirect('/sw2_nav.html', 302));
  }
});
