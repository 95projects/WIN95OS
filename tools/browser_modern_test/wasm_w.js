// SPDX-License-Identifier: MPL-2.0
// Copyright (c) 2026 Quadrat
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
// Worker: laedt WebAssembly und rechnet
onmessage = async function (e) {
  try {
    var r = await fetch(e.data.url); var b = await r.arrayBuffer();
    var m = await WebAssembly.instantiate(b, {});
    postMessage({ fib: String(m.instance.exports.t_fib()), sieve: String(m.instance.exports.t_sieve()), ok: typeof WebAssembly.Memory });
  } catch (er) { postMessage({ fehler: String(er && er.stack || er) }); }
};
