#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Erzeugt kernel/av1_cdf.inc (struct av1_cdfs + Init/Zaehler-Funktionen) aus den Default_*_Cdf-Tabellen in kernel/av1_tab.inc.
import re, sys
tab = open(sys.argv[1]).read()
out = sys.argv[2]
fields = []   # (name, dims(list), default_name, kind)
for m in re.finditer(r'static const uint16_t (Default_[A-Za-z0-9_]+_Cdf)((?:\[\d+\])+)', tab):
    dn = m.group(1); dims = [int(x) for x in re.findall(r'\[(\d+)\]', m.group(2))]
    fields.append((dn, dims))
coef = {'Txb_Skip', 'Eob_Pt_16', 'Eob_Pt_32', 'Eob_Pt_64', 'Eob_Pt_128', 'Eob_Pt_256', 'Eob_Pt_512', 'Eob_Pt_1024', 'Eob_Extra', 'Dc_Sign', 'Coeff_Base_Eob', 'Coeff_Base', 'Coeff_Br'}
o = ['/* Automatisch erzeugt von tools/av1/cdf_erzeugen.py. Nicht von Hand aendern. */\n', 'struct av1_cdfs {\n']
inits_nc, inits_c, names = [], [], []
def dimstr(d): return ''.join(f'[{x}]' for x in d)
for dn, dims in fields:
    base = dn[len('Default_'):-len('_Cdf')]
    name = base.lower()
    if base in coef:
        d = dims[1:]
        o.append(f'    uint16_t {name}{dimstr(d)};\n')
        inits_c.append(f'    memcpy(c->{name}, {dn}[idx], sizeof(c->{name}));\n')
        names.append((name, d))
    elif name in ('mv_joint', 'mv_class', 'mv_fr', 'mv_class0_fr'):
        d = [2] + dims
        o.append(f'    uint16_t {name}{dimstr(d)};\n')
        inits_nc.append(f'    for (int i = 0; i < 2; i++) memcpy(c->{name}[i], {dn}, sizeof(c->{name}[i]));\n')
        names.append((name, d))
    elif name in ('mv_bit', 'mv_class0_bit', 'mv_hp', 'mv_class0_hp', 'mv_sign'):
        d = [2, 2] + dims
        o.append(f'    uint16_t {name}{dimstr(d)};\n')
        inits_nc.append(f'    for (int i = 0; i < 2; i++) for (int j = 0; j < 2; j++) memcpy(c->{name}[i][j], {dn}, sizeof(c->{name}[i][j]));\n')
        names.append((name, d))
    elif name == 'delta_lf':
        o.append(f'    uint16_t delta_lf{dimstr(dims)};\n    uint16_t delta_lf_multi[4]{dimstr(dims)};\n')
        inits_nc.append(f'    memcpy(c->delta_lf, {dn}, sizeof(c->delta_lf));\n    for (int i = 0; i < 4; i++) memcpy(c->delta_lf_multi[i], {dn}, sizeof(c->delta_lf_multi[i]));\n')
        names.append(('delta_lf', dims)); names.append(('delta_lf_multi', [4] + dims))
    else:
        o.append(f'    uint16_t {name}{dimstr(dims)};\n')
        inits_nc.append(f'    memcpy(c->{name}, {dn}, sizeof(c->{name}));\n')
        names.append((name, dims))
o.append('};\n\n')
o.append('static void cdf_init_nc(struct av1_cdfs* c) {\n' + ''.join(inits_nc) + '}\n\n')
o.append('static void cdf_init_coef(struct av1_cdfs* c, int idx) {\n' + ''.join(inits_c) + '}\n\n')
o.append('/* Symbolzaehler (letztes Element jeder CDF) auf 0 */\nstatic void cdf_zaehler_null(struct av1_cdfs* c) {\n')
for name, d in names:
    n = 1
    for x in d[:-1]: n *= x
    o.append(f'    for (int i = 0; i < {n}; i++) ((uint16_t*)c->{name})[i * {d[-1]} + {d[-1] - 1}] = 0;\n')
o.append('}\n')
open(out, 'w').write(''.join(o))
print(len(names), 'Felder', file=sys.stderr)
