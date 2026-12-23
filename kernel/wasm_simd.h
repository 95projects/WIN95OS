/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* SIMD-Ausfuehrung (v128 = 2 Slots). Wird von wasm_run.c eingebunden. */
typedef union { uint8_t u8[16]; int8_t i8[16]; uint16_t u16[8]; int16_t i16[8]; uint32_t u32[4]; int32_t i32[4]; uint64_t u64[2]; int64_t i64[2]; float f32[4]; double f64[2]; } v128;

static inline int8_t  sat_s8(int32_t x)  { return x < -128 ? -128 : x > 127 ? 127 : (int8_t)x; }
static inline uint8_t sat_u8(int32_t x)  { return x < 0 ? 0 : x > 255 ? 255 : (uint8_t)x; }
static inline int16_t sat_s16(int32_t x) { return x < -32768 ? -32768 : x > 32767 ? 32767 : (int16_t)x; }
static inline uint16_t sat_u16(int32_t x){ return x < 0 ? 0 : x > 65535 ? 65535 : (uint16_t)x; }

#define VBIN(F, T, EXPR) { for (unsigned i = 0; i < sizeof(a->F) / sizeof(a->F[0]); i++) { T x = a->F[i], y = b->F[i]; r.F[i] = (EXPR); } }
#define VUN(F, T, EXPR)  { for (unsigned i = 0; i < sizeof(a->F) / sizeof(a->F[0]); i++) { T x = a->F[i]; r.F[i] = (EXPR); } }
#define VCMP(F, T, O, COND) { for (unsigned i = 0; i < sizeof(a->F) / sizeof(a->F[0]); i++) { T x = a->F[i], y = b->F[i]; r.O[i] = (COND) ? -1 : 0; } }

static inline uint8_t vpopcnt8(uint8_t x) { x = (uint8_t)(x - ((x >> 1) & 0x55)); x = (uint8_t)((x & 0x33) + ((x >> 2) & 0x33)); return (uint8_t)((x + (x >> 4)) & 0x0F); }

/* Rueckgabe: neuer sp; *trap = Meldung bei Falle. mb/msz: Speicher; pc: Immediates (werden verbraucht). */
static uint64_t* simd_ausfuehren(uint32_t s, uint64_t* sp, const uint32_t** pcp, uint8_t* mb, uint64_t msz, const char** trap) {
    const uint32_t* pc = *pcp;
    v128 r; v128 *a, *b, *c3;
#define OOB(ea, n) ((ea) + (n) > msz)
    switch (s) {
    /* ── Laden/Speichern ── */
    case 0: { uint64_t ea = (uint64_t)(uint32_t)sp[-1] + *pc++; if (OOB(ea, 16)) goto oob; memcpy(&sp[-1], mb + ea, 8); memcpy(&sp[0], mb + ea + 8, 8); sp++; break; }
    case 1: case 2: { uint64_t ea = (uint64_t)(uint32_t)sp[-1] + *pc++; if (OOB(ea, 8)) goto oob; for (int i = 0; i < 8; i++) { if (s == 1) r.i16[i] = (int8_t)mb[ea + i]; else r.u16[i] = mb[ea + i]; } memcpy(&sp[-1], &r, 16); sp++; break; }
    case 3: case 4: { uint64_t ea = (uint64_t)(uint32_t)sp[-1] + *pc++; if (OOB(ea, 8)) goto oob; for (int i = 0; i < 4; i++) { uint16_t q; memcpy(&q, mb + ea + 2 * i, 2); if (s == 3) r.i32[i] = (int16_t)q; else r.u32[i] = q; } memcpy(&sp[-1], &r, 16); sp++; break; }
    case 5: case 6: { uint64_t ea = (uint64_t)(uint32_t)sp[-1] + *pc++; if (OOB(ea, 8)) goto oob; for (int i = 0; i < 2; i++) { uint32_t q; memcpy(&q, mb + ea + 4 * i, 4); if (s == 5) r.i64[i] = (int32_t)q; else r.u64[i] = q; } memcpy(&sp[-1], &r, 16); sp++; break; }
    case 7: { uint64_t ea = (uint64_t)(uint32_t)sp[-1] + *pc++; if (OOB(ea, 1)) goto oob; memset(&r, mb[ea], 16); memcpy(&sp[-1], &r, 16); sp++; break; }
    case 8: { uint64_t ea = (uint64_t)(uint32_t)sp[-1] + *pc++; if (OOB(ea, 2)) goto oob; uint16_t q; memcpy(&q, mb + ea, 2); for (int i = 0; i < 8; i++) r.u16[i] = q; memcpy(&sp[-1], &r, 16); sp++; break; }
    case 9: { uint64_t ea = (uint64_t)(uint32_t)sp[-1] + *pc++; if (OOB(ea, 4)) goto oob; uint32_t q; memcpy(&q, mb + ea, 4); for (int i = 0; i < 4; i++) r.u32[i] = q; memcpy(&sp[-1], &r, 16); sp++; break; }
    case 10: { uint64_t ea = (uint64_t)(uint32_t)sp[-1] + *pc++; if (OOB(ea, 8)) goto oob; uint64_t q; memcpy(&q, mb + ea, 8); sp[-1] = q; sp[0] = q; sp++; break; }
    case 11: { uint64_t ea = (uint64_t)(uint32_t)sp[-3] + *pc++; if (OOB(ea, 16)) goto oob; memcpy(mb + ea, &sp[-2], 16); sp -= 3; break; }
    case 12: { memcpy(&sp[0], pc, 8); memcpy(&sp[1], pc + 2, 8); pc += 4; sp += 2; break; }
    case 92: { uint64_t ea = (uint64_t)(uint32_t)sp[-1] + *pc++; if (OOB(ea, 4)) goto oob; uint32_t q; memcpy(&q, mb + ea, 4); sp[-1] = q; sp[0] = 0; sp++; break; }
    case 93: { uint64_t ea = (uint64_t)(uint32_t)sp[-1] + *pc++; if (OOB(ea, 8)) goto oob; uint64_t q; memcpy(&q, mb + ea, 8); sp[-1] = q; sp[0] = 0; sp++; break; }
    case 84: case 85: case 86: case 87: {     /* load_lane: [addr, v] -> v */
        uint32_t off = *pc++, ln = *pc++; uint64_t ea = (uint64_t)(uint32_t)sp[-3] + off; v128* v = (v128*)&sp[-2];
        if (s == 84) { if (OOB(ea, 1)) goto oob; v->u8[ln] = mb[ea]; }
        else if (s == 85) { if (OOB(ea, 2)) goto oob; memcpy(&v->u16[ln], mb + ea, 2); }
        else if (s == 86) { if (OOB(ea, 4)) goto oob; memcpy(&v->u32[ln], mb + ea, 4); }
        else { if (OOB(ea, 8)) goto oob; memcpy(&v->u64[ln], mb + ea, 8); }
        sp[-3] = sp[-2]; sp[-2] = sp[-1]; sp--; break; }
    case 88: case 89: case 90: case 91: {     /* store_lane: [addr, v] -> */
        uint32_t off = *pc++, ln = *pc++; uint64_t ea = (uint64_t)(uint32_t)sp[-3] + off; v128* v = (v128*)&sp[-2];
        if (s == 88) { if (OOB(ea, 1)) goto oob; mb[ea] = v->u8[ln]; }
        else if (s == 89) { if (OOB(ea, 2)) goto oob; memcpy(mb + ea, &v->u16[ln], 2); }
        else if (s == 90) { if (OOB(ea, 4)) goto oob; memcpy(mb + ea, &v->u32[ln], 4); }
        else { if (OOB(ea, 8)) goto oob; memcpy(mb + ea, &v->u64[ln], 8); }
        sp -= 3; break; }
    /* ── shuffle / swizzle / splat / lanes ── */
    case 13: {
        a = (v128*)&sp[-4]; b = (v128*)&sp[-2]; uint8_t idx[16]; memcpy(idx, pc, 16); pc += 4;
        for (int i = 0; i < 16; i++) r.u8[i] = idx[i] < 16 ? a->u8[idx[i]] : b->u8[idx[i] - 16];
        *a = r; sp -= 2; break; }
    case 14: { a = (v128*)&sp[-4]; b = (v128*)&sp[-2]; for (int i = 0; i < 16; i++) r.u8[i] = b->u8[i] < 16 ? a->u8[b->u8[i]] : 0; *a = r; sp -= 2; break; }
    case 15: { memset(&r, (uint8_t)sp[-1], 16); memcpy(&sp[-1], &r, 16); sp++; break; }
    case 16: { for (int i = 0; i < 8; i++) r.u16[i] = (uint16_t)sp[-1]; memcpy(&sp[-1], &r, 16); sp++; break; }
    case 17: case 19: { for (int i = 0; i < 4; i++) r.u32[i] = (uint32_t)sp[-1]; memcpy(&sp[-1], &r, 16); sp++; break; }
    case 18: case 20: { sp[0] = sp[-1]; sp++; break; }
    case 21: { uint32_t ln = *pc++; a = (v128*)&sp[-2]; sp[-2] = (uint32_t)(int32_t)a->i8[ln]; sp--; break; }
    case 22: { uint32_t ln = *pc++; a = (v128*)&sp[-2]; sp[-2] = a->u8[ln]; sp--; break; }
    case 23: { uint32_t ln = *pc++; a = (v128*)&sp[-3]; a->u8[ln] = (uint8_t)sp[-1]; sp--; break; }
    case 24: { uint32_t ln = *pc++; a = (v128*)&sp[-2]; sp[-2] = (uint32_t)(int32_t)a->i16[ln]; sp--; break; }
    case 25: { uint32_t ln = *pc++; a = (v128*)&sp[-2]; sp[-2] = a->u16[ln]; sp--; break; }
    case 26: { uint32_t ln = *pc++; a = (v128*)&sp[-3]; a->u16[ln] = (uint16_t)sp[-1]; sp--; break; }
    case 27: case 31: { uint32_t ln = *pc++; a = (v128*)&sp[-2]; sp[-2] = a->u32[ln]; sp--; break; }
    case 28: case 32: { uint32_t ln = *pc++; a = (v128*)&sp[-3]; a->u32[ln] = (uint32_t)sp[-1]; sp--; break; }
    case 29: case 33: { uint32_t ln = *pc++; a = (v128*)&sp[-2]; sp[-2] = a->u64[ln]; sp--; break; }
    case 30: case 34: { uint32_t ln = *pc++; a = (v128*)&sp[-3]; a->u64[ln] = sp[-1]; sp--; break; }
    default: {
        /* alle uebrigen: Stapeleffekt je nach Klasse */
        switch (s) {
        case 77: case 94: case 95: case 96: case 97: case 98: case 103: case 104: case 105: case 106:
        case 116: case 117: case 122: case 124: case 125: case 126: case 127: case 128: case 129: case 135: case 136: case 137: case 138:
        case 148: case 160: case 161: case 167: case 168: case 169: case 170: case 192: case 193: case 199: case 200: case 201: case 202:
        case 224: case 225: case 227: case 236: case 237: case 239:
        case 248: case 249: case 250: case 251: case 252: case 253: case 254: case 255:
            a = (v128*)&sp[-2]; memset(&r, 0, 16);
            switch (s) {
            case 77: r.u64[0] = ~a->u64[0]; r.u64[1] = ~a->u64[1]; break;
            case 94: r.f32[0] = (float)a->f64[0]; r.f32[1] = (float)a->f64[1]; break;
            case 95: { float x0 = a->f32[0], x1 = a->f32[1]; r.f64[0] = x0; r.f64[1] = x1; break; }
            case 96: VUN(i8, int8_t, (int8_t)(x < 0 ? -x : x)); break;
            case 97: VUN(u8, uint8_t, (uint8_t)(0 - x)); break;
            case 98: VUN(u8, uint8_t, vpopcnt8(x)); break;
            case 103: VUN(f32, float, f32_ceil(x)); break;
            case 104: VUN(f32, float, f32_floor(x)); break;
            case 105: VUN(f32, float, f32_trunc(x)); break;
            case 106: VUN(f32, float, f32_nearest(x)); break;
            case 116: VUN(f64, double, f64_ceil(x)); break;
            case 117: VUN(f64, double, f64_floor(x)); break;
            case 122: VUN(f64, double, f64_trunc(x)); break;
            case 148: VUN(f64, double, f64_nearest(x)); break;
            case 124: for (int i = 0; i < 8; i++) r.i16[i] = (int16_t)(a->i8[2 * i] + a->i8[2 * i + 1]); break;
            case 125: for (int i = 0; i < 8; i++) r.u16[i] = (uint16_t)(a->u8[2 * i] + a->u8[2 * i + 1]); break;
            case 126: for (int i = 0; i < 4; i++) r.i32[i] = a->i16[2 * i] + a->i16[2 * i + 1]; break;
            case 127: for (int i = 0; i < 4; i++) r.u32[i] = (uint32_t)a->u16[2 * i] + a->u16[2 * i + 1]; break;
            case 128: VUN(i16, int16_t, (int16_t)(x < 0 ? -x : x)); break;
            case 129: VUN(u16, uint16_t, (uint16_t)(0 - x)); break;
            case 135: for (int i = 0; i < 8; i++) r.i16[i] = a->i8[i]; break;
            case 136: for (int i = 0; i < 8; i++) r.i16[i] = a->i8[8 + i]; break;
            case 137: for (int i = 0; i < 8; i++) r.u16[i] = a->u8[i]; break;
            case 138: for (int i = 0; i < 8; i++) r.u16[i] = a->u8[8 + i]; break;
            case 160: VUN(i32, int32_t, (int32_t)(x < 0 ? 0u - (uint32_t)x : (uint32_t)x)); break;
            case 161: VUN(u32, uint32_t, 0u - x); break;
            case 167: for (int i = 0; i < 4; i++) r.i32[i] = a->i16[i]; break;
            case 168: for (int i = 0; i < 4; i++) r.i32[i] = a->i16[4 + i]; break;
            case 169: for (int i = 0; i < 4; i++) r.u32[i] = a->u16[i]; break;
            case 170: for (int i = 0; i < 4; i++) r.u32[i] = a->u16[4 + i]; break;
            case 192: VUN(i64, int64_t, (int64_t)(x < 0 ? 0ull - (uint64_t)x : (uint64_t)x)); break;
            case 193: VUN(u64, uint64_t, 0ull - x); break;
            case 199: for (int i = 0; i < 2; i++) r.i64[i] = a->i32[i]; break;
            case 200: for (int i = 0; i < 2; i++) r.i64[i] = a->i32[2 + i]; break;
            case 201: for (int i = 0; i < 2; i++) r.u64[i] = a->u32[i]; break;
            case 202: for (int i = 0; i < 2; i++) r.u64[i] = a->u32[2 + i]; break;
            case 224: VUN(u32, uint32_t, x & 0x7FFFFFFFu); break;
            case 225: VUN(u32, uint32_t, x ^ 0x80000000u); break;
            case 227: VUN(f32, float, __builtin_sqrtf(x)); break;
            case 236: VUN(u64, uint64_t, x & 0x7FFFFFFFFFFFFFFFull); break;
            case 237: VUN(u64, uint64_t, x ^ 0x8000000000000000ull); break;
            case 239: VUN(f64, double, __builtin_sqrt(x)); break;
            case 248: for (int i = 0; i < 4; i++) r.i32[i] = sat_i32((double)a->f32[i]); break;
            case 249: for (int i = 0; i < 4; i++) r.u32[i] = sat_u32((double)a->f32[i]); break;
            case 250: for (int i = 0; i < 4; i++) r.f32[i] = (float)a->i32[i]; break;
            case 251: for (int i = 0; i < 4; i++) r.f32[i] = (float)a->u32[i]; break;
            case 252: for (int i = 0; i < 2; i++) r.i32[i] = sat_i32(a->f64[i]); break;
            case 253: for (int i = 0; i < 2; i++) r.u32[i] = sat_u32(a->f64[i]); break;
            case 254: for (int i = 0; i < 2; i++) r.f64[i] = (double)a->i32[i]; break;
            case 255: for (int i = 0; i < 2; i++) r.f64[i] = (double)a->u32[i]; break;
            }
            *a = r; break;
        case 83: a = (v128*)&sp[-2]; sp[-2] = (a->u64[0] | a->u64[1]) != 0; sp--; break;
        case 99: a = (v128*)&sp[-2]; { uint32_t ok = 1; for (int i = 0; i < 16; i++) if (!a->u8[i]) ok = 0; sp[-2] = ok; sp--; } break;
        case 131: a = (v128*)&sp[-2]; { uint32_t ok = 1; for (int i = 0; i < 8; i++) if (!a->u16[i]) ok = 0; sp[-2] = ok; sp--; } break;
        case 163: a = (v128*)&sp[-2]; { uint32_t ok = 1; for (int i = 0; i < 4; i++) if (!a->u32[i]) ok = 0; sp[-2] = ok; sp--; } break;
        case 195: a = (v128*)&sp[-2]; sp[-2] = a->u64[0] && a->u64[1]; sp--; break;
        case 100: a = (v128*)&sp[-2]; { uint32_t m = 0; for (int i = 0; i < 16; i++) m |= (uint32_t)(a->u8[i] >> 7) << i; sp[-2] = m; sp--; } break;
        case 132: a = (v128*)&sp[-2]; { uint32_t m = 0; for (int i = 0; i < 8; i++) m |= (uint32_t)(a->u16[i] >> 15) << i; sp[-2] = m; sp--; } break;
        case 164: a = (v128*)&sp[-2]; { uint32_t m = 0; for (int i = 0; i < 4; i++) m |= (a->u32[i] >> 31) << i; sp[-2] = m; sp--; } break;
        case 196: a = (v128*)&sp[-2]; sp[-2] = (uint32_t)((a->u64[0] >> 63) | ((a->u64[1] >> 63) << 1)); sp--; break;
        case 107: case 108: case 109: case 139: case 140: case 141: case 171: case 172: case 173: case 203: case 204: case 205:
            { uint32_t n = (uint32_t)sp[-1]; a = (v128*)&sp[-3]; sp--;
              switch (s) {
              case 107: { unsigned k = n & 7; for (int i = 0; i < 16; i++) a->u8[i] = (uint8_t)(a->u8[i] << k); break; }
              case 108: { unsigned k = n & 7; for (int i = 0; i < 16; i++) a->i8[i] = (int8_t)(a->i8[i] >> k); break; }
              case 109: { unsigned k = n & 7; for (int i = 0; i < 16; i++) a->u8[i] = (uint8_t)(a->u8[i] >> k); break; }
              case 139: { unsigned k = n & 15; for (int i = 0; i < 8; i++) a->u16[i] = (uint16_t)(a->u16[i] << k); break; }
              case 140: { unsigned k = n & 15; for (int i = 0; i < 8; i++) a->i16[i] = (int16_t)(a->i16[i] >> k); break; }
              case 141: { unsigned k = n & 15; for (int i = 0; i < 8; i++) a->u16[i] = (uint16_t)(a->u16[i] >> k); break; }
              case 171: { unsigned k = n & 31; for (int i = 0; i < 4; i++) a->u32[i] <<= k; break; }
              case 172: { unsigned k = n & 31; for (int i = 0; i < 4; i++) a->i32[i] >>= k; break; }
              case 173: { unsigned k = n & 31; for (int i = 0; i < 4; i++) a->u32[i] >>= k; break; }
              case 203: { unsigned k = n & 63; for (int i = 0; i < 2; i++) a->u64[i] <<= k; break; }
              case 204: { unsigned k = n & 63; for (int i = 0; i < 2; i++) a->i64[i] >>= k; break; }
              case 205: { unsigned k = n & 63; for (int i = 0; i < 2; i++) a->u64[i] >>= k; break; }
              } }
            break;
        case 82:   /* bitselect(a, b, c): (a & c) | (b & ~c) */
            a = (v128*)&sp[-6]; b = (v128*)&sp[-4]; c3 = (v128*)&sp[-2];
            r.u64[0] = (a->u64[0] & c3->u64[0]) | (b->u64[0] & ~c3->u64[0]); r.u64[1] = (a->u64[1] & c3->u64[1]) | (b->u64[1] & ~c3->u64[1]);
            *a = r; sp -= 4; break;
        default:
            /* binaere Operationen */
            a = (v128*)&sp[-4]; b = (v128*)&sp[-2]; memset(&r, 0, 16);
            switch (s) {
            case 35: VCMP(u8, uint8_t, i8, x == y); break;
            case 36: VCMP(u8, uint8_t, i8, x != y); break;
            case 37: VCMP(i8, int8_t, i8, x < y); break;
            case 38: VCMP(u8, uint8_t, i8, x < y); break;
            case 39: VCMP(i8, int8_t, i8, x > y); break;
            case 40: VCMP(u8, uint8_t, i8, x > y); break;
            case 41: VCMP(i8, int8_t, i8, x <= y); break;
            case 42: VCMP(u8, uint8_t, i8, x <= y); break;
            case 43: VCMP(i8, int8_t, i8, x >= y); break;
            case 44: VCMP(u8, uint8_t, i8, x >= y); break;
            case 45: VCMP(u16, uint16_t, i16, x == y); break;
            case 46: VCMP(u16, uint16_t, i16, x != y); break;
            case 47: VCMP(i16, int16_t, i16, x < y); break;
            case 48: VCMP(u16, uint16_t, i16, x < y); break;
            case 49: VCMP(i16, int16_t, i16, x > y); break;
            case 50: VCMP(u16, uint16_t, i16, x > y); break;
            case 51: VCMP(i16, int16_t, i16, x <= y); break;
            case 52: VCMP(u16, uint16_t, i16, x <= y); break;
            case 53: VCMP(i16, int16_t, i16, x >= y); break;
            case 54: VCMP(u16, uint16_t, i16, x >= y); break;
            case 55: VCMP(u32, uint32_t, i32, x == y); break;
            case 56: VCMP(u32, uint32_t, i32, x != y); break;
            case 57: VCMP(i32, int32_t, i32, x < y); break;
            case 58: VCMP(u32, uint32_t, i32, x < y); break;
            case 59: VCMP(i32, int32_t, i32, x > y); break;
            case 60: VCMP(u32, uint32_t, i32, x > y); break;
            case 61: VCMP(i32, int32_t, i32, x <= y); break;
            case 62: VCMP(u32, uint32_t, i32, x <= y); break;
            case 63: VCMP(i32, int32_t, i32, x >= y); break;
            case 64: VCMP(u32, uint32_t, i32, x >= y); break;
            case 65: VCMP(f32, float, i32, x == y); break;
            case 66: VCMP(f32, float, i32, x != y); break;
            case 67: VCMP(f32, float, i32, x < y); break;
            case 68: VCMP(f32, float, i32, x > y); break;
            case 69: VCMP(f32, float, i32, x <= y); break;
            case 70: VCMP(f32, float, i32, x >= y); break;
            case 71: VCMP(f64, double, i64, x == y); break;
            case 72: VCMP(f64, double, i64, x != y); break;
            case 73: VCMP(f64, double, i64, x < y); break;
            case 74: VCMP(f64, double, i64, x > y); break;
            case 75: VCMP(f64, double, i64, x <= y); break;
            case 76: VCMP(f64, double, i64, x >= y); break;
            case 78: r.u64[0] = a->u64[0] & b->u64[0]; r.u64[1] = a->u64[1] & b->u64[1]; break;
            case 79: r.u64[0] = a->u64[0] & ~b->u64[0]; r.u64[1] = a->u64[1] & ~b->u64[1]; break;
            case 80: r.u64[0] = a->u64[0] | b->u64[0]; r.u64[1] = a->u64[1] | b->u64[1]; break;
            case 81: r.u64[0] = a->u64[0] ^ b->u64[0]; r.u64[1] = a->u64[1] ^ b->u64[1]; break;
            case 101: for (int i = 0; i < 8; i++) { r.i8[i] = sat_s8(a->i16[i]); r.i8[8 + i] = sat_s8(b->i16[i]); } break;
            case 102: for (int i = 0; i < 8; i++) { r.u8[i] = sat_u8(a->i16[i]); r.u8[8 + i] = sat_u8(b->i16[i]); } break;
            case 110: VBIN(u8, uint8_t, (uint8_t)(x + y)); break;
            case 111: VBIN(i8, int8_t, sat_s8((int32_t)x + y)); break;
            case 112: VBIN(u8, uint8_t, sat_u8((int32_t)x + y)); break;
            case 113: VBIN(u8, uint8_t, (uint8_t)(x - y)); break;
            case 114: VBIN(i8, int8_t, sat_s8((int32_t)x - y)); break;
            case 115: VBIN(u8, uint8_t, sat_u8((int32_t)x - y)); break;
            case 118: VBIN(i8, int8_t, x < y ? x : y); break;
            case 119: VBIN(u8, uint8_t, x < y ? x : y); break;
            case 120: VBIN(i8, int8_t, x > y ? x : y); break;
            case 121: VBIN(u8, uint8_t, x > y ? x : y); break;
            case 123: VBIN(u8, uint8_t, (uint8_t)(((uint32_t)x + y + 1) >> 1)); break;
            case 130: VBIN(i16, int16_t, sat_s16(((int32_t)x * y + 0x4000) >> 15)); break;
            case 133: for (int i = 0; i < 4; i++) { r.i16[i] = sat_s16(a->i32[i]); r.i16[4 + i] = sat_s16(b->i32[i]); } break;
            case 134: for (int i = 0; i < 4; i++) { r.u16[i] = sat_u16(a->i32[i]); r.u16[4 + i] = sat_u16(b->i32[i]); } break;
            case 142: VBIN(u16, uint16_t, (uint16_t)(x + y)); break;
            case 143: VBIN(i16, int16_t, sat_s16((int32_t)x + y)); break;
            case 144: VBIN(u16, uint16_t, sat_u16((int32_t)x + y)); break;
            case 145: VBIN(u16, uint16_t, (uint16_t)(x - y)); break;
            case 146: VBIN(i16, int16_t, sat_s16((int32_t)x - y)); break;
            case 147: VBIN(u16, uint16_t, sat_u16((int32_t)x - y)); break;
            case 149: VBIN(u16, uint16_t, (uint16_t)((uint32_t)x * y)); break;
            case 150: VBIN(i16, int16_t, x < y ? x : y); break;
            case 151: VBIN(u16, uint16_t, x < y ? x : y); break;
            case 152: VBIN(i16, int16_t, x > y ? x : y); break;
            case 153: VBIN(u16, uint16_t, x > y ? x : y); break;
            case 155: VBIN(u16, uint16_t, (uint16_t)(((uint32_t)x + y + 1) >> 1)); break;
            case 156: for (int i = 0; i < 8; i++) r.i16[i] = (int16_t)(a->i8[i] * b->i8[i]); break;
            case 157: for (int i = 0; i < 8; i++) r.i16[i] = (int16_t)(a->i8[8 + i] * b->i8[8 + i]); break;
            case 158: for (int i = 0; i < 8; i++) r.u16[i] = (uint16_t)(a->u8[i] * b->u8[i]); break;
            case 159: for (int i = 0; i < 8; i++) r.u16[i] = (uint16_t)(a->u8[8 + i] * b->u8[8 + i]); break;
            case 174: VBIN(u32, uint32_t, x + y); break;
            case 177: VBIN(u32, uint32_t, x - y); break;
            case 181: VBIN(u32, uint32_t, x * y); break;
            case 182: VBIN(i32, int32_t, x < y ? x : y); break;
            case 183: VBIN(u32, uint32_t, x < y ? x : y); break;
            case 184: VBIN(i32, int32_t, x > y ? x : y); break;
            case 185: VBIN(u32, uint32_t, x > y ? x : y); break;
            case 186: for (int i = 0; i < 4; i++) r.i32[i] = (int32_t)((uint32_t)((int32_t)a->i16[2 * i] * b->i16[2 * i]) + (uint32_t)((int32_t)a->i16[2 * i + 1] * b->i16[2 * i + 1])); break;
            case 188: for (int i = 0; i < 4; i++) r.i32[i] = (int32_t)a->i16[i] * b->i16[i]; break;
            case 189: for (int i = 0; i < 4; i++) r.i32[i] = (int32_t)a->i16[4 + i] * b->i16[4 + i]; break;
            case 190: for (int i = 0; i < 4; i++) r.u32[i] = (uint32_t)a->u16[i] * b->u16[i]; break;
            case 191: for (int i = 0; i < 4; i++) r.u32[i] = (uint32_t)a->u16[4 + i] * b->u16[4 + i]; break;
            case 206: VBIN(u64, uint64_t, x + y); break;
            case 209: VBIN(u64, uint64_t, x - y); break;
            case 213: VBIN(u64, uint64_t, x * y); break;
            case 214: VCMP(u64, uint64_t, i64, x == y); break;
            case 215: VCMP(u64, uint64_t, i64, x != y); break;
            case 216: VCMP(i64, int64_t, i64, x < y); break;
            case 217: VCMP(i64, int64_t, i64, x > y); break;
            case 218: VCMP(i64, int64_t, i64, x <= y); break;
            case 219: VCMP(i64, int64_t, i64, x >= y); break;
            case 220: for (int i = 0; i < 2; i++) r.i64[i] = (int64_t)a->i32[i] * b->i32[i]; break;
            case 221: for (int i = 0; i < 2; i++) r.i64[i] = (int64_t)a->i32[2 + i] * b->i32[2 + i]; break;
            case 222: for (int i = 0; i < 2; i++) r.u64[i] = (uint64_t)a->u32[i] * b->u32[i]; break;
            case 223: for (int i = 0; i < 2; i++) r.u64[i] = (uint64_t)a->u32[2 + i] * b->u32[2 + i]; break;
            case 228: VBIN(f32, float, x + y); break;
            case 229: VBIN(f32, float, x - y); break;
            case 230: VBIN(f32, float, x * y); break;
            case 231: VBIN(f32, float, x / y); break;
            case 232: VBIN(f32, float, f32_min(x, y)); break;
            case 233: VBIN(f32, float, f32_max(x, y)); break;
            case 234: VBIN(f32, float, y < x ? y : x); break;
            case 235: VBIN(f32, float, x < y ? y : x); break;
            case 240: VBIN(f64, double, x + y); break;
            case 241: VBIN(f64, double, x - y); break;
            case 242: VBIN(f64, double, x * y); break;
            case 243: VBIN(f64, double, x / y); break;
            case 244: VBIN(f64, double, f64_min(x, y)); break;
            case 245: VBIN(f64, double, f64_max(x, y)); break;
            case 246: VBIN(f64, double, y < x ? y : x); break;
            case 247: VBIN(f64, double, x < y ? y : x); break;
            default: *trap = "unsupported SIMD instruction"; return 0;
            }
            *a = r; sp -= 2; break;
        }
        break; }
    }
    *pcp = pc;
    return sp;
oob:
    *trap = "memory access out of bounds";
    return 0;
#undef OOB
}
