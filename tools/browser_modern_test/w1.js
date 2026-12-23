// SPDX-License-Identifier: MPL-2.0
// Copyright (c) 2026 Quadrat
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
importScripts('/helfer.js'); var n = 0;
onmessage = function (e) {
  n++;
  if (e.data === 'fetch') { fetch('/hallo.txt').then(function (r) { return r.text(); }).then(function (t) { postMessage('fetch: ' + JSON.stringify(t)); }); return; }
  postMessage({ von: 'worker', zahl: e.data.zahl * 2, liste: e.data.liste.concat([n]), buf: new Uint8Array([1, 2, 3]).buffer, summe: helfer(3, 4), name: self.name, ort: location.pathname });
};
setTimeout(function () { postMessage('timer 100ms'); }, 100);
Promise.resolve().then(function () { postMessage('mikroaufgabe'); });
console.log('im Worker gestartet');
