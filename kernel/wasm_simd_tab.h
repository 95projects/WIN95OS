/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* SIMD-Validierung (wird in wasm.c nach struct fc eingebunden) */
/* Klassen: U v->v, B vv->v, T vvv->v, S v->i32, H v,i32->v, L i32->v (Laden), W i32,v (Speichern), C const, X shuffle, P splat, E extract, R replace, M lane-laden, N lane-speichern */
static char simd_klasse(uint32_t s) {
    if (s <= 6) return 'L';
    if (s >= 7 && s <= 10) return 'L';
    if (s == 11) return 'W';
    if (s == 12) return 'C';
    if (s == 13) return 'X';
    if (s == 14) return 'B';
    if (s >= 15 && s <= 20) return 'P';
    if (s >= 21 && s <= 34) { static const char k[14] = { 'E','E','R','E','E','R','E','R','E','R','E','R','E','R' }; return k[s - 21]; }
    if ((s >= 35 && s <= 76)) return 'B';
    if (s == 77) return 'U';
    if (s >= 78 && s <= 81) return 'B';
    if (s == 82) return 'T';
    if (s == 83) return 'S';
    if (s >= 84 && s <= 87) return 'M';
    if (s >= 88 && s <= 91) return 'N';
    if (s == 92 || s == 93) return 'L';
    if (s == 94 || s == 95) return 'U';
    if (s >= 96 && s <= 98) return 'U';
    if (s == 99 || s == 100) return 'S';
    if (s == 101 || s == 102) return 'B';
    if (s >= 103 && s <= 106) return 'U';
    if (s >= 107 && s <= 109) return 'H';
    if (s >= 110 && s <= 115) return 'B';
    if (s == 116 || s == 117) return 'U';
    if (s >= 118 && s <= 121) return 'B';
    if (s == 122) return 'U';
    if (s == 123) return 'B';
    if (s >= 124 && s <= 127) return 'U';
    if (s == 128 || s == 129) return 'U';
    if (s == 130) return 'B';
    if (s == 131 || s == 132) return 'S';
    if (s == 133 || s == 134) return 'B';
    if (s >= 135 && s <= 138) return 'U';
    if (s >= 139 && s <= 141) return 'H';
    if (s >= 142 && s <= 147) return 'B';
    if (s == 148) return 'U';
    if (s >= 149 && s <= 153) return 'B';
    if (s >= 155 && s <= 159) return 'B';
    if (s == 160 || s == 161) return 'U';
    if (s == 163 || s == 164) return 'S';
    if (s >= 167 && s <= 170) return 'U';
    if (s >= 171 && s <= 173) return 'H';
    if (s == 174 || s == 177) return 'B';
    if (s >= 181 && s <= 186) return 'B';
    if (s >= 188 && s <= 191) return 'B';
    if (s == 192 || s == 193) return 'U';
    if (s == 195 || s == 196) return 'S';
    if (s >= 199 && s <= 202) return 'U';
    if (s >= 203 && s <= 205) return 'H';
    if (s == 206 || s == 209) return 'B';
    if (s >= 213 && s <= 223) return 'B';
    if (s == 224 || s == 225 || s == 227) return 'U';
    if (s >= 228 && s <= 235) return 'B';
    if (s == 236 || s == 237 || s == 239) return 'U';
    if (s >= 240 && s <= 247) return 'B';
    if (s >= 248 && s <= 255) return 'U';
    return 0;
}
static int simd_validieren(struct fc* c, uint32_t s) {
    struct rd* r = c->r;
    char k = simd_klasse(s);
    if (!k) return 0;
    uint32_t off = 0, lane = 0;
    switch (k) {
    case 'U': pop(c, WT_V128); push(c, WT_V128); emit(c, OP_SIMD_BASIS + s); return 1;
    case 'B': pop(c, WT_V128); pop(c, WT_V128); push(c, WT_V128); emit(c, OP_SIMD_BASIS + s); return 1;
    case 'T': pop(c, WT_V128); pop(c, WT_V128); pop(c, WT_V128); push(c, WT_V128); emit(c, OP_SIMD_BASIS + s); return 1;
    case 'S': pop(c, WT_V128); push(c, WT_I32); emit(c, OP_SIMD_BASIS + s); return 1;
    case 'H': pop(c, WT_I32); pop(c, WT_V128); push(c, WT_V128); emit(c, OP_SIMD_BASIS + s); return 1;
    case 'L': {
        static const uint8_t al[] = { 4, 3, 3, 3, 3, 3, 3, 0, 1, 2, 3 };
        uint32_t a = s <= 10 ? al[s] : (s == 92 ? 2 : 3);
        if (!memarg(c, a, &off)) return 1;
        pop(c, WT_I32); push(c, WT_V128); emit(c, OP_SIMD_BASIS + s); emit(c, off); return 1; }
    case 'W':
        if (!memarg(c, 4, &off)) return 1;
        pop(c, WT_V128); pop(c, WT_I32); emit(c, OP_SIMD_BASIS + s); emit(c, off); return 1;
    case 'C': {
        if (r->e - r->p < 16) { fehl(r, "unexpected end"); c->bad = 1; return 1; }
        push(c, WT_V128); emit(c, OP_SIMD_BASIS + s);
        for (int i = 0; i < 4; i++) { uint32_t w; memcpy(&w, r->p + 4 * i, 4); emit(c, w); }
        r->p += 16; return 1; }
    case 'X': {
        if (r->e - r->p < 16) { fehl(r, "unexpected end"); c->bad = 1; return 1; }
        for (int i = 0; i < 16; i++) if (r->p[i] >= 32) { fc_fehl(c, "invalid lane index"); return 1; }
        pop(c, WT_V128); pop(c, WT_V128); push(c, WT_V128); emit(c, OP_SIMD_BASIS + s);
        for (int i = 0; i < 4; i++) { uint32_t w; memcpy(&w, r->p + 4 * i, 4); emit(c, w); }
        r->p += 16; return 1; }
    case 'P': {
        static const uint8_t t[] = { WT_I32, WT_I32, WT_I32, WT_I64, WT_F32, WT_F64 };
        pop(c, t[s - 15]); push(c, WT_V128); emit(c, OP_SIMD_BASIS + s); return 1; }
    case 'E': case 'R': {
        static const uint8_t lanes[] = { 16,16,16, 8,8,8, 4,4, 2,2, 4,4, 2,2 };
        static const uint8_t ty[] = { WT_I32,WT_I32,WT_I32, WT_I32,WT_I32,WT_I32, WT_I32,WT_I32, WT_I64,WT_I64, WT_F32,WT_F32, WT_F64,WT_F64 };
        uint32_t i = s - 21;
        lane = rd_u8(r); if (r->bad) { c->bad = 1; return 1; }
        if (lane >= lanes[i]) { fc_fehl(c, "invalid lane index"); return 1; }
        if (k == 'E') { pop(c, WT_V128); push(c, ty[i]); }
        else { pop(c, ty[i]); pop(c, WT_V128); push(c, WT_V128); }
        emit(c, OP_SIMD_BASIS + s); emit(c, lane); return 1; }
    case 'M': case 'N': {
        uint32_t i = (s - 84) & 3; static const uint8_t lanes[] = { 16, 8, 4, 2 };
        if (!memarg(c, i, &off)) return 1;
        lane = rd_u8(r); if (r->bad) { c->bad = 1; return 1; }
        if (lane >= lanes[i]) { fc_fehl(c, "invalid lane index"); return 1; }
        if (k == 'M') { pop(c, WT_V128); pop(c, WT_I32); push(c, WT_V128); }
        else { pop(c, WT_V128); pop(c, WT_I32); }
        emit(c, OP_SIMD_BASIS + s); emit(c, off); emit(c, lane); return 1; }
    }
    return 0;
}
