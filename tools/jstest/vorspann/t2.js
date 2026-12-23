// SPDX-License-Identifier: MPL-2.0
// Copyright (c) 2026 Quadrat
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
/* Warteschlange + Zwischenspeicher fuer fetch (Symbol-Flut wie bei YouTube) */
var n0 = netzlog.length, fertig = 0, fehler = 0, api = 0, bytes = [];
for (var i = 0; i < 40; i++) fetch('http://example.com/icon' + (i % 10) + '.svg').then(function (r) { return r.arrayBuffer(); }).then(function (b) { fertig++; bytes.push(b.byteLength); }, function () { fehler++; });
for (var j = 0; j < 3; j++) fetch('http://example.com/api/browse?x=' + j).then(function (r) { api++; }, function () { fehler++; });
fetch('http://example.com/fail.svg').then(function () { fehler += 100; }, function () { fertig += 1000; });
ok(netzlog.length - n0 <= 8, 'hoechstens 8 sofort gestartet: ' + (netzlog.length - n0));
var nest2 = f => { var n = 0; (function g() { if (++n < 200) Promise.resolve().then(g); else f(); })() };
nest2(() => {
  ok(fertig === 1040 && fehler === 0 && api === 3, 'alle fertig: fertig=' + fertig + ' fehler=' + fehler + ' api=' + api);
  var svg = netzlog.slice(n0).filter(x => /icon\d\.svg/.test(x[2])).length;
  ok(svg === 10, 'gleiche Symbole nur einmal geladen: ' + svg);
  ok(bytes.every(b => b === bytes[0]), 'Kopien gleich gross');
  var apiPos = netzlog.slice(n0).findIndex(x => /api\/browse/.test(x[2])), lastSvg = netzlog.slice(n0).map(x => /icon\d\.svg/.test(x[2])).lastIndexOf(true);
  ok(apiPos >= 0 && apiPos < lastSvg, 'Datenabruf ueberholt Symbole: api@' + apiPos + ' letztes Symbol@' + lastSvg);
  P('QUEUE ' + out.length + ' ok');
});
