#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Erzeugt kernel/vp9_tab.c aus den Standardtabellen des VP9-Bitstroms (Quelle: libvpx, BSD-Lizenz; dieselben Werte stehen in der VP9-Spezifikation).
# Aufruf: tabellen_holen.py <libvpx-Verzeichnis> <ausgabe.c>
import re, sys
root = sys.argv[1]
def lies(f): return open(f"{root}/{f}").read()
def koerper(text, start_regex):
    m = re.search(start_regex, text)
    if not m: raise SystemExit("nicht gefunden: " + start_regex)
    i = text.index('=', m.end()) + 1
    j = text.index('{', i); d = 0; k = j
    while True:
        c = text[k]
        if c == '{': d += 1
        elif c == '}':
            d -= 1
            if d == 0: break
        k += 1
    b = text[j:k+1]
    b = re.sub(r'//[^\n]*', '', b)
    return b
T = []
def tab(datei, name_re, typ, name, dims):
    T.append(f"static const {typ} {name}{dims} = {koerper(lies(datei), name_re)};\n")
ent = 'vp9/common/vp9_entropy.c'; mod = 'vp9/common/vp9_entropymode.c'; sc = 'vp9/common/vp9_scan.c'
tab(ent, r'vp9_coefband_trans_8x8plus\[1024\]', 'uint8_t', 'vp9_band_8x8plus', '[1024]')
tab(ent, r'vp9_coefband_trans_4x4\[16\]', 'uint8_t', 'vp9_band_4x4', '[16]')
tab(ent, r'vp9_pareto8_full\[COEFF_PROB_MODELS\]\[MODEL_NODES\]', 'uint8_t', 'vp9_pareto8', '[255][8]')
for s in ('4x4', '8x8', '16x16', '32x32'):
    tab(ent, rf'default_coef_probs_{s}\[PLANE_TYPES\]', 'uint8_t', f'vp9_coef_{s}', '[2][2][6][6][3]')
tab(mod, r'vp9_kf_y_mode_prob\[INTRA_MODES\]\[INTRA_MODES\]\[INTRA_MODES - 1\]', 'uint8_t', 'vp9_kf_y_mode', '[10][10][9]')
tab(mod, r'vp9_kf_uv_mode_prob\[INTRA_MODES\]\[INTRA_MODES - 1\]', 'uint8_t', 'vp9_kf_uv_mode', '[10][9]')
tab(mod, r'default_if_y_probs\[BLOCK_SIZE_GROUPS\]\[INTRA_MODES - 1\]', 'uint8_t', 'vp9_if_y', '[4][9]')
tab(mod, r'default_if_uv_probs\[INTRA_MODES\]\[INTRA_MODES - 1\]', 'uint8_t', 'vp9_if_uv', '[10][9]')
tab(mod, r'vp9_kf_partition_probs\[PARTITION_CONTEXTS\]\s*\[PARTITION_TYPES - 1\]', 'uint8_t', 'vp9_kf_partition', '[16][3]')
tab(mod, r'default_partition_probs\[PARTITION_CONTEXTS\]\[PARTITION_TYPES - 1\]', 'uint8_t', 'vp9_partition', '[16][3]')
tab(mod, r'default_inter_mode_probs\[INTER_MODE_CONTEXTS\]\[INTER_MODES - 1\]', 'uint8_t', 'vp9_inter_mode', '[7][3]')
tab(mod, r'default_intra_inter_p\[INTRA_INTER_CONTEXTS\]', 'uint8_t', 'vp9_intra_inter', '[4]')
tab(mod, r'default_comp_inter_p\[COMP_INTER_CONTEXTS\]', 'uint8_t', 'vp9_comp_inter', '[5]')
tab(mod, r'default_comp_ref_p\[REF_CONTEXTS\]', 'uint8_t', 'vp9_comp_ref', '[5]')
tab(mod, r'default_single_ref_p\[REF_CONTEXTS\]\[2\]', 'uint8_t', 'vp9_single_ref', '[5][2]')
tab(mod, r'default_skip_probs\[SKIP_CONTEXTS\]', 'uint8_t', 'vp9_skip', '[3]')
tab(mod, r'default_switchable_interp_prob\[SWITCHABLE_FILTER_CONTEXTS\]\s*\[SWITCHABLE_FILTERS - 1\]', 'uint8_t', 'vp9_interp', '[4][2]')
for n, sz in (('default_scan_4x4',16),('col_scan_4x4',16),('row_scan_4x4',16),('default_scan_8x8',64),('col_scan_8x8',64),('row_scan_8x8',64),
              ('default_scan_16x16',256),('col_scan_16x16',256),('row_scan_16x16',256),('default_scan_32x32',1024)):
    tab(sc, rf'\b{n}\[{sz}\]\)', 'int16_t', 'vp9_' + n, f'[{sz}]')
    tab(sc, rf'\b{n}_neighbors\[{sz+1} \* MAX_NEIGHBORS\]\)', 'int16_t', 'vp9_' + n + '_nb', f'[{(sz+1)*2}]')
q = 'vp9/common/vp9_quant_common.c'
tab(q, r'static const int16_t dc_qlookup\[QINDEX_RANGE\]', 'int16_t', 'vp9_dc_q', '[256]')
tab(q, r'static const int16_t ac_qlookup\[QINDEX_RANGE\]', 'int16_t', 'vp9_ac_q', '[256]')
f = 'vp9/common/vp9_filter.c'
for n, o in (('sub_pel_filters_8', 'vp9_f_regular'), ('sub_pel_filters_8lp', 'vp9_f_smooth'), ('sub_pel_filters_8s', 'vp9_f_sharp'), ('bilinear_filters', 'vp9_f_bilinear')):
    tab(f, rf'\b{n}\[SUBPEL_SHIFTS\]\)', 'int16_t', o, '[16][8]')
out = open(sys.argv[2], 'w')
out.write("/* Win95OS - VP9: Standardtabellen. ERZEUGT von tools/vp9/tabellen_holen.py aus den Tabellen des VP9-Bitstroms\n * (libvpx, BSD-Lizenz, Copyright The WebM Project Authors; identisch mit der VP9-Spezifikation). Nicht von Hand aendern. */\n#include <stdint.h>\n\n")
out.write("".join(T))

# ---- Inverse Transformationen (1-D Kerne aus vpx_dsp/inv_txfm.c) ----
src = lies('vpx_dsp/inv_txfm.c'); cm = lies('vpx_dsp/txfm_common.h')
def schnitt(a, b): 
    i = src.index(a); j = src.index(b, i); return src[i:j]
kern = (schnitt('void iadst4_c(', 'void vpx_idct4x4_16_add_c') + schnitt('void iadst8_c(', 'void vpx_idct8x8_64_add_c') +
        schnitt('void iadst16_c(', 'void vpx_idct16x16_256_add_c') + schnitt('void idct32_c(', 'void vpx_idct32x32_1024_add_c'))
kern = re.sub(r'^void ', 'static void ', kern, flags=re.M)
konst = ''.join(re.findall(r'static const tran_coef_t (?:cospi_\d+_64|sinpi_\d_9) = \d+;\n', cm))
wht = schnitt('void vpx_iwht4x4_16_add_c(', 'void vpx_iwht4x4_1_add_c')
wht = wht.replace('void vpx_iwht4x4_16_add_c', 'static void vp9_iwht4x4_add')
o2 = open(sys.argv[2].replace('vp9_tab.inc', 'vp9_itx.inc'), 'w')
o2.write("/* Win95OS - VP9: inverse Transformationen (1-D Kerne). ERZEUGT von tools/vp9/tabellen_holen.py aus libvpx vpx_dsp/inv_txfm.c\n * (BSD-Lizenz, Copyright The WebM Project Authors). Nicht von Hand aendern. Erwartet: tran_low_t, tran_high_t, tran_coef_t, WRAPLOW,\n * dct_const_round_shift, clip_pixel_add, ROUND_POWER_OF_TWO, UNIT_QUANT_SHIFT. */\n")
o2.write(konst + "\n" + wht + "\n" + kern)

# ---- Intra-Vorhersage (vpx_dsp/intrapred.c, nur der 8-Bit-Teil) ----
ip = lies('vpx_dsp/intrapred.c')
ip = ip[:ip.index('#if CONFIG_VP9_HIGHBITDEPTH')]
ip = ip[ip.index('#define DST('):]
ip = re.sub(r'^void vpx_', 'static void vpx_', ip, flags=re.M)
o3 = open(sys.argv[2].replace('vp9_tab.inc', 'vp9_ipred.inc'), 'w')
o3.write("/* Win95OS - VP9: Intra-Vorhersage. ERZEUGT von tools/vp9/tabellen_holen.py aus libvpx vpx_dsp/intrapred.c (BSD-Lizenz,\n * Copyright The WebM Project Authors). Nicht von Hand aendern. Erwartet: INLINE, clip_pixel, ptrdiff_t, memcpy/memset. */\n")
o3.write(ip)

# ---- Kleine Nachschlagetabellen (woertlich aus libvpx, Enum-Namen werden in vp9.c definiert) ----
def stueck(datei, anfang_re, ende_re):
    t = lies(datei)
    m = re.search(anfang_re, t, re.M)
    if not m: raise SystemExit("nicht gefunden: " + anfang_re)
    e = re.search(ende_re, t[m.end():], re.M)
    if not e: raise SystemExit("Ende nicht gefunden: " + ende_re)
    s = t[m.start():m.end() + e.start()]
    s = re.sub(r'//[^\n]*', '', s)
    s = re.sub(r'DECLARE_ALIGNED\(\d+, ', '', s)
    return s
def deklaration(datei, name_re):
    t = lies(datei)
    m = re.search(name_re, t, re.M)
    if not m: raise SystemExit("nicht gefunden: " + name_re)
    a = t.rfind('\n', 0, m.start()) + 1
    j = t.index('{', m.end()); d = 0; k = j
    while True:
        c = t[k]
        if c == '{': d += 1
        elif c == '}':
            d -= 1
            if d == 0: break
        k += 1
    k = t.index(';', k) + 1
    s = re.sub(r'//[^\n]*', '', t[a:k])
    s = re.sub(r'/\*.*?\*/', '', s, flags=re.S)
    if s.startswith('const'): s = 'static ' + s
    return s + "\n"
cd = 'vp9/common/vp9_common_data.c'
D = []
for n in ('num_4x4_blocks_wide_lookup', 'num_4x4_blocks_high_lookup', 'num_8x8_blocks_wide_lookup', 'num_8x8_blocks_high_lookup',
          'size_group_lookup', 'subsize_lookup', 'max_txsize_lookup', 'tx_mode_to_biggest_tx_size', 'uv_txsize_lookup'):
    D.append(deklaration(cd, rf'^const \w+ {n}\['))
D.append(deklaration('vp9/common/vp9_reconintra.c', r'^const TX_TYPE intra_mode_to_tx_type_lookup\['))
mr = 'vp9/common/vp9_mvref_common.h'
for n in ('mode_2_counter', 'counter_to_context', 'mv_ref_blocks', 'idx_n_column_to_subblock'):
    D.append(deklaration(mr, rf'^static const \w+ {n}\['))
D.append(stueck('vp9/common/vp9_loopfilter.c', r'^static const uint64_t left_64x64_txform_mask', r'^static void update_sharpness'))
D.append("static const uint8_t inv_map_table[255] = " + koerper(lies('vp9/decoder/vp9_dsubexp.c'), r'static uint8_t inv_map_table\[MAX_PROB\]') + ";\n")
o4 = open(sys.argv[2].replace('vp9_tab.inc', 'vp9_data.inc'), 'w')
o4.write("/* Win95OS - VP9: kleine Nachschlagetabellen. ERZEUGT von tools/vp9/tabellen_holen.py aus libvpx (BSD-Lizenz, Copyright The WebM Project\n * Authors). Nicht von Hand aendern. Erwartet die Enums BLOCK_*, TX_*, PARTITION_*, DCT_DCT.., MB_MODE_COUNT und struct position. */\n")
o4.write("".join(D))

# ---- Kontextfunktionen fuer die Referenzbilder (vp9_pred_common.c, woertlich bis auf Typnamen) ----
pc = lies('vp9/common/vp9_pred_common.c')
pc = pc[pc.index('int vp9_compound_reference_allowed'):]
pc = re.sub(r'//[^\n]*', '', pc)
pc = re.sub(r'^\s*assert\(.*?\);\n', '', pc, flags=re.M)
pc = pc.replace('const VP9_COMMON *cm', 'const struct vp9_ctx *cm').replace('VP9_COMMON *cm', 'struct vp9_ctx *cm')
pc = pc.replace('const MACROBLOCKD *xd', 'const struct vp9_ctx *xd').replace('MV_REFERENCE_FRAME', 'int').replace('REFS_PER_FRAME', '3')
pc = re.sub(r'^(int|void) vp9_', r'static \1 vp9_', pc, flags=re.M)
o5 = open(sys.argv[2].replace('vp9_tab.inc', 'vp9_ctx.inc'), 'w')
o5.write("/* Win95OS - VP9: Kontextbildung fuer Referenzbilder. ERZEUGT von tools/vp9/tabellen_holen.py aus libvpx vp9/common/vp9_pred_common.c\n * (BSD-Lizenz, Copyright The WebM Project Authors). Nicht von Hand aendern. */\n")
o5.write(pc)
