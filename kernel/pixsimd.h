/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef PIXSIMD_H
#define PIXSIMD_H
/*
 * Pixelschleifen des Malers mit SSE2 (4 Pixel je Schritt), Ergebnis bitgleich zur Einzelpixel-Rechnung (cv_misch):
 *   kanal = (alt * (255 - a) + neu * a + 127) / 255
 * Ziel ist 0x00RRGGBB (Alpha-Byte wird auf 0 geschrieben). Ohne SSE2 (Host-Tests anderer Art) laeuft die gleiche Rechnung einzeln.
 * Die Dateien, die das einbinden, werden mit -msse2 uebersetzt (Makefile: KERN_SIMD_SRC); der Task-Wechsel sichert den XMM-Zustand.
 */
#include <stdint.h>
#ifdef __SSE2__
#include <emmintrin.h>
#endif
/* AVX2 (8 Pixel je Schritt, render_gfx.c), nur wenn die CPU es kann und der Taskwechsel den YMM-Zustand sichert (task.h).
 * Gibt die Anzahl bearbeiteter Pixel zurueck (Vielfaches von 8); den Rest machen die Schleifen unten. */
extern int g_cpu_avx2;
int px_blend_span_avx2(uint32_t* d, int n, uint32_t c, int a);
int px_mische_puffer_avx2(uint32_t* d, const uint32_t* s, int n, int ws);

/* Konstante Farbe c (0x00RRGGBB) mit Deckkraft a (1..254) ueber n Pixel */
static inline void px_blend_span(uint32_t* d, int n, uint32_t c, int a) {
    if (g_cpu_avx2 && n >= 16) { int k = px_blend_span_avx2(d, n, c, a); d += k; n -= k; }
    uint32_t ia = (uint32_t)(255 - a), ua = (uint32_t)a;
#ifdef __SSE2__
    const __m128i m = _mm_set1_epi32(0x00FF00FF), k127 = _mm_set1_epi16(127), k1 = _mm_set1_epi16(1);
    const __m128i viA = _mm_set1_epi16((short)ia);
    const __m128i cRB = _mm_mullo_epi16(_mm_set1_epi32((int)(c & 0x00FF00FF)), _mm_set1_epi16((short)ua));
    const __m128i cG = _mm_mullo_epi16(_mm_set1_epi32((int)((c >> 8) & 0xFF)), _mm_set1_epi16((short)ua));
    for (; n >= 4; n -= 4, d += 4) {
        __m128i o = _mm_loadu_si128((const __m128i*)d);
        __m128i rb = _mm_and_si128(o, m), g = _mm_and_si128(_mm_srli_epi32(o, 8), _mm_set1_epi32(0xFF));
        rb = _mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(rb, viA), cRB), k127);
        g = _mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(g, viA), cG), k127);
        rb = _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(rb, k1), _mm_srli_epi16(rb, 8)), 8);
        g = _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(g, k1), _mm_srli_epi16(g, 8)), 8);
        _mm_storeu_si128((__m128i*)d, _mm_or_si128(rb, _mm_slli_epi32(g, 8)));
    }
#endif
    uint32_t cr = (c >> 16) & 255, cg = (c >> 8) & 255, cb = c & 255;
    while (n-- > 0) {
        uint32_t o = *d;
        uint32_t r = (((o >> 16) & 255) * ia + cr * ua + 127) / 255;
        uint32_t g = (((o >> 8) & 255) * ia + cg * ua + 127) / 255;
        uint32_t b = ((o & 255) * ia + cb * ua + 127) / 255;
        *d++ = (r << 16) | (g << 8) | b;
    }
}

/* Zwei Puffer mischen: d = (s * ws + d * (255 - ws) + 127) / 255 je Kanal, ws = 0..255 (Gewicht von s) */
static inline void px_mische_puffer(uint32_t* d, const uint32_t* s, int n, int ws) {
    if (g_cpu_avx2 && n >= 16) { int k = px_mische_puffer_avx2(d, s, n, ws); d += k; s += k; n -= k; }
    uint32_t wd = (uint32_t)(255 - ws), us = (uint32_t)ws;
#ifdef __SSE2__
    const __m128i m = _mm_set1_epi32(0x00FF00FF), k127 = _mm_set1_epi16(127), k1 = _mm_set1_epi16(1), m8 = _mm_set1_epi32(0xFF);
    const __m128i vws = _mm_set1_epi16((short)us), vwd = _mm_set1_epi16((short)wd);
    for (; n >= 4; n -= 4, d += 4, s += 4) {
        __m128i o = _mm_loadu_si128((const __m128i*)s), v = _mm_loadu_si128((const __m128i*)d);
        __m128i rb = _mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(_mm_and_si128(o, m), vws), _mm_mullo_epi16(_mm_and_si128(v, m), vwd)), k127);
        __m128i g = _mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(_mm_and_si128(_mm_srli_epi32(o, 8), m8), vws), _mm_mullo_epi16(_mm_and_si128(_mm_srli_epi32(v, 8), m8), vwd)), k127);
        rb = _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(rb, k1), _mm_srli_epi16(rb, 8)), 8);
        g = _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(g, k1), _mm_srli_epi16(g, 8)), 8);
        _mm_storeu_si128((__m128i*)d, _mm_or_si128(rb, _mm_slli_epi32(g, 8)));
    }
#endif
    while (n-- > 0) {
        uint32_t o = *s++, v = *d;
        uint32_t r = (((o >> 16) & 255) * us + ((v >> 16) & 255) * wd + 127) / 255;
        uint32_t g = (((o >> 8) & 255) * us + ((v >> 8) & 255) * wd + 127) / 255;
        uint32_t b = ((o & 255) * us + (v & 255) * wd + 127) / 255;
        *d++ = (r << 16) | (g << 8) | b;
    }
}

/* Ein Pixel mit Deckkraft (0..255), gleiche Rechnung */
static inline void px_blend1(uint32_t* d, uint32_t c, int a) {
    if (a <= 0) return;
    if (a >= 255) { *d = c & 0xFFFFFF; return; }
    uint32_t o = *d, ia = (uint32_t)(255 - a), ua = (uint32_t)a;
    uint32_t r = (((o >> 16) & 255) * ia + ((c >> 16) & 255) * ua + 127) / 255;
    uint32_t g = (((o >> 8) & 255) * ia + ((c >> 8) & 255) * ua + 127) / 255;
    uint32_t b = ((o & 255) * ia + (c & 255) * ua + 127) / 255;
    *d = (r << 16) | (g << 8) | b;
}
#endif
