/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "font.h"
#include "utf8.h"
#include "text.h"
/* UTF-8-Zellenglyphen (nur Kernel; font.c selbst bleibt fuer Userspace/Bootmanager unveraendert) */

#define FZ_N 512
static struct { uint32_t cp; uint8_t zellen; uint8_t d[32]; } fz_cache[FZ_N];

const uint8_t* font_cp_glyph(uint32_t cp, int* zellen) {
    if (cp < 0x100) { *zellen = 1; return font_get_glyph((char)cp); }
    if (cp == 0x20AC) { *zellen = 1; return font_get_glyph((char)128); }
    unsigned h = (cp * 2654435761u) >> 23;      /* 9 Bit */
    for (int k = 0; k < 4; k++) {
        unsigned e = (h + k) & (FZ_N - 1);
        if (fz_cache[e].cp == cp && fz_cache[e].zellen) { *zellen = fz_cache[e].zellen; return fz_cache[e].d; }
        if (!fz_cache[e].zellen || k == 3) {
            fz_cache[e].zellen = 0;
            int z = txt_zelle_glyph(cp, fz_cache[e].d);
            fz_cache[e].cp = cp; fz_cache[e].zellen = (uint8_t)z;
            *zellen = z; return fz_cache[e].d;
        }
    }
    *zellen = 1; return font_get_glyph((char)0);
}

const uint8_t* font_utf8_glyph(const char* s, int* i, int* zellen) {
    uint32_t cp; int l = utf8_lesen(s, *i, -1, &cp);
    if (cp == 0xFFFD && l == 1 && (unsigned char)s[*i] >= 0x80) cp = (unsigned char)s[*i];   /* einzelnes Byte: Latin-1 (aeltere Texte, Tastatur) */
    *i += l;
    if (cp < 0x20) { *zellen = 1; return font_get_glyph((char)0); }
    return font_cp_glyph(cp, zellen);
}

int font_utf8_zellen(const char* s, int n) {
    int z = 0;
    for (int i = 0; n < 0 ? s[i] : i < n; ) { int c; font_utf8_glyph(s, &i, &c); z += c; }
    return z;
}

#include "framebuffer.h"
/* Text (UTF-8) auf den Bildschirm: Zellraster 8x16, CJK/Emoji 2 Zellen. bg < 0: durchsichtig. schatten: schwarzer Versatz +1/+1.
 * maxz: hoechstens so viele Zellen (< 0 = unbegrenzt). Rueckgabe: gezeichnete Zellen. */
int font_text_fb(int x, int y, const char* s, uint32_t fg, int64_t bg, int schatten, int maxz) {
    int cx = 0;
    for (int i = 0; s[i]; ) {
        int z; const uint8_t* g = font_utf8_glyph(s, &i, &z);
        if (maxz >= 0 && cx + z > maxz) break;
        for (int c = 0; c < z; c++) {
            const uint8_t* gl = g + c * 16;
            int px0 = x + (cx + c) * FONT_WIDTH;
            for (int gy = 0; gy < FONT_HEIGHT; gy++) {
                uint8_t line = gl[gy];
                for (int gx = 0; gx < FONT_WIDTH; gx++) {
                    if (line & (0x80 >> gx)) {
                        if (schatten) fb_put_pixel(px0 + gx + 1, y + gy + 1, 0x00000000);
                        fb_put_pixel(px0 + gx, y + gy, fg);
                    } else if (bg >= 0) fb_put_pixel(px0 + gx, y + gy, (uint32_t)bg);
                }
            }
        }
        cx += z;
    }
    return cx;
}
