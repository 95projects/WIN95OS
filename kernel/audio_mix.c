/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "audio_mix.h"
#include "audio_tab.h"

int amx_art(uint32_t src, uint32_t dst) {
    if (src < 4000 || dst == 0) return -1;
    if (src == dst) return 0;
    if (src < dst) return 1;
    if (src <= 2 * dst) return 2;
    return -1;
}
int amx_halb(int art) { return art == 2 ? AMX_T2 / 2 : AMX_T1 / 2; }
uint64_t amx_schritt(uint32_t src, uint32_t dst) { return ((uint64_t)src << 24) / dst; }

uint32_t amx_lautstaerke_q15(uint8_t p) { if (p > 100) p = 100; return amx_laut[p]; }

void amx_block_mischen(const int16_t* ring, uint64_t pos, uint64_t schritt, int art, int32_t* L, int32_t* R) {
    const uint32_t mask = AMX_RING - 1;
    if (art == 0) {
        for (int n = 0; n < AMX_BLK; n++) {
            uint32_t i = (uint32_t)(pos >> 24) & mask;
            L[n] += ring[2 * i]; R[n] += ring[2 * i + 1];
            pos += schritt;
        }
        return;
    }
    const int T = (art == 2) ? AMX_T2 : AMX_T1;
    for (int n = 0; n < AMX_BLK; n++) {
        uint64_t ip = pos >> 24;
        uint32_t fr = (uint32_t)pos & 0xFFFFFFu;
        uint32_t ph = fr >> 16, w = (fr >> 8) & 255u;
        uint32_t i0 = (uint32_t)(ip - (uint64_t)(T / 2 - 1));
        int64_t sl = 0, sr = 0;
        if (art == 2) {
            const int16_t* a = amx_sinc2[ph]; const int16_t* b = amx_sinc2[ph + 1];
            for (int k = 0; k < T; k++) {
                int32_t c = a[k] + (((int32_t)(b[k] - a[k]) * (int32_t)w) >> 8);
                uint32_t i = (i0 + (uint32_t)k) & mask;
                sl += (int64_t)c * ring[2 * i]; sr += (int64_t)c * ring[2 * i + 1];
            }
        } else {
            const int16_t* a = amx_sinc1[ph]; const int16_t* b = amx_sinc1[ph + 1];
            for (int k = 0; k < T; k++) {
                int32_t c = a[k] + (((int32_t)(b[k] - a[k]) * (int32_t)w) >> 8);
                uint32_t i = (i0 + (uint32_t)k) & mask;
                sl += (int64_t)c * ring[2 * i]; sr += (int64_t)c * ring[2 * i + 1];
            }
        }
        L[n] += (int32_t)((sl + 16384) >> 15); R[n] += (int32_t)((sr + 16384) >> 15);
        pos += schritt;
    }
}

#define KNIE 26000
#define REST (32767 - KNIE)
static inline int32_t weich(int32_t x) {
    int32_t a = x < 0 ? -x : x;
    if (a <= KNIE) return x;
    int32_t ueber = a - KNIE;
    int32_t y = KNIE + (int32_t)(((int64_t)ueber * REST) / (ueber + REST));
    return x < 0 ? -y : y;
}
static inline int16_t klemmen(int64_t v) { return v > 32767 ? 32767 : v < -32768 ? -32768 : (int16_t)v; }

void amx_ausgabe(const int32_t* L, const int32_t* R, int begrenzen, uint32_t g0, uint32_t g1, uint32_t* rng, int16_t* aus) {
    if (g0 == 0 && g1 == 0) { for (int n = 0; n < AMX_BLK * 2; n++) aus[n] = 0; return; }
    int unity = (g0 == 32768u && g1 == 32768u);
    uint32_t r = *rng ? *rng : 0x1234567u;
    for (int n = 0; n < AMX_BLK; n++) {
        int32_t l = L[n], rr = R[n];
        if (begrenzen) { l = weich(l); rr = weich(rr); }
        if (unity) { aus[2 * n] = klemmen(l); aus[2 * n + 1] = klemmen(rr); continue; }
        int32_t g = (int32_t)g0 + (int32_t)((((int64_t)g1 - (int64_t)g0) * n) >> 10);
        int64_t vl = (int64_t)l * g, vr = (int64_t)rr * g;
        r ^= r << 13; r ^= r >> 17; r ^= r << 5;
        int32_t dl = (int32_t)(r & 0x7FFF) + (int32_t)((r >> 15) & 0x7FFF) - 32767;     /* TPDF, +-1 LSB (in Einheiten von 2^-15 LSB) */
        r ^= r << 13; r ^= r >> 17; r ^= r << 5;
        int32_t dr = (int32_t)(r & 0x7FFF) + (int32_t)((r >> 15) & 0x7FFF) - 32767;
        aus[2 * n]     = klemmen((vl + dl + 16384) >> 15);
        aus[2 * n + 1] = klemmen((vr + dr + 16384) >> 15);
    }
    *rng = r;
}
