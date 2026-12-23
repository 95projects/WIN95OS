// SPDX-License-Identifier: MPL-2.0
// Copyright (c) 2026 Quadrat
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
self.addEventListener('install', function () { /* kein skipWaiting: bleibt wartend */ });
self.addEventListener('activate', function (e) { e.waitUntil(self.clients.claim()); });
self.addEventListener('fetch', function (e) { if (new URL(e.request.url).pathname === '/sw3_v.txt') e.respondWith(new Response('version B')); });
self.addEventListener('message', function (e) { if (e.data === 'skip') { self.skipWaiting(); e.source.postMessage('B skippt'); } else e.source.postMessage('B hat: ' + e.data); });
