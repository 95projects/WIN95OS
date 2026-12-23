#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""Erzeugt kernel/qjs_worker_prelude.js aus den mit //#W+ ... //#W- markierten Abschnitten von kernel/qjs_prelude.js
und der Vorlage kernel/qjs_worker_prelude.tpl.js (Platzhalter //@@ABSCHNITTE@@). Nach Aenderungen am Hauptvorspann erneut ausfuehren."""
import re, sys
haupt = open('kernel/qjs_prelude.js', encoding='utf-8').read()
tpl = open('kernel/qjs_worker_prelude.tpl.js', encoding='utf-8').read()
teile = re.findall(r'//#W\+\n(.*?)//#W-\n', haupt, re.S)
if not teile: sys.exit('keine Abschnitte markiert')
out = tpl.replace('//@@ABSCHNITTE@@', '\n'.join(teile))
open('kernel/qjs_worker_prelude.js', 'w', encoding='utf-8').write(out)
print('Abschnitte:', len(teile), 'Bytes:', len(out))

# Service-Worker-Vorspann aus derselben Quelle
tpl2 = open('kernel/qjs_sw_prelude.tpl.js', encoding='utf-8').read()
out2 = tpl2.replace('//@@ABSCHNITTE@@', '\n'.join(teile))
open('kernel/qjs_sw_prelude.js', 'w', encoding='utf-8').write(out2)
print('SW-Vorspann Bytes:', len(out2))
