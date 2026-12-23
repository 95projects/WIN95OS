// SPDX-License-Identifier: MPL-2.0
// Copyright (c) 2026 Quadrat
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
import { eins, zwei } from './lib/a.js';
import standard from '../m/b.js';
import { wurzel } from '/m/root.js';
document.getElementById('r1').innerHTML = 'r1: main ok eins=' + eins + ' zwei=' + zwei + ' b=' + standard + ' wurzel=' + wurzel + ' meta=' + (import.meta.url.indexOf('m/main.js') > 0);
import('./dyn.js').then(function (m) { document.getElementById('r2').innerHTML = 'r2: import() ok ' + m.dyn; }, function (e) { document.getElementById('r2').innerHTML = 'r2: import() FEHLER ' + e; });
