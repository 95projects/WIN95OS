/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef UTF8_H
#define UTF8_H
#include <stdint.h>
/*
 * UTF-8-Helfer (Nov 2026: der Browser haelt Text im DOM als UTF-8, vorher Latin-1).
 * Ungueltige Bytes zaehlen als einzelnes Zeichen U+FFFD (1 Byte lang), Folgebytes ohne Startbyte ebenso --
 * so kommt jede Schleife voran und kein Offset bleibt haengen.
 */

/* Ist c ein Folgebyte (10xxxxxx)? */
static inline int utf8_folge(unsigned char c) { return (c & 0xC0) == 0x80; }

/* Zeichen ab s[i] lesen (n = verfuegbare Bytes ab s, < 0 = bis NUL); Rueckgabe Laenge in Byte (>= 1), *cp = Codepunkt */
static inline int utf8_lesen(const char* s, int i, int n, uint32_t* cp) {
    const unsigned char* p = (const unsigned char*)s + i;
    unsigned c = p[0];
    if (c < 0x80) { *cp = c; return 1; }
    int l = c >= 0xC2 && c <= 0xDF ? 2 : c >= 0xE0 && c <= 0xEF ? 3 : c >= 0xF0 && c <= 0xF4 ? 4 : 0;
    if (!l) { *cp = 0xFFFD; return 1; }
    int rest = n < 0 ? 4 : n - i;
    if (rest < l) { *cp = 0xFFFD; return 1; }
    uint32_t v = c & (l == 2 ? 0x1F : l == 3 ? 0x0F : 0x07);
    for (int k = 1; k < l; k++) { if (!utf8_folge(p[k])) { *cp = 0xFFFD; return 1; } v = (v << 6) | (p[k] & 0x3F); }
    if ((l == 3 && (v < 0x800 || (v >= 0xD800 && v <= 0xDFFF))) || (l == 4 && (v < 0x10000 || v > 0x10FFFF))) { *cp = 0xFFFD; return 1; }
    *cp = v; return l;
}
/* Codepunkt schreiben (o braucht 4 Byte); Laenge */
static inline int utf8_schreiben(uint32_t cp, char* o) {
    if (cp < 0x80) { o[0] = (char)cp; return 1; }
    if (cp < 0x800) { o[0] = (char)(0xC0 | (cp >> 6)); o[1] = (char)(0x80 | (cp & 63)); return 2; }
    if ((cp >= 0xD800 && cp <= 0xDFFF) || cp > 0x10FFFF) cp = 0xFFFD;
    if (cp < 0x10000) { o[0] = (char)(0xE0 | (cp >> 12)); o[1] = (char)(0x80 | ((cp >> 6) & 63)); o[2] = (char)(0x80 | (cp & 63)); return 3; }
    { o[0] = (char)(0xF0 | (cp >> 18)); o[1] = (char)(0x80 | ((cp >> 12) & 63)); o[2] = (char)(0x80 | ((cp >> 6) & 63)); o[3] = (char)(0x80 | (cp & 63)); return 4; }
    return 0;
}
/* Bytelaenge des Zeichens ab i (>= 1, 0 am Ende) */
static inline int utf8_laenge_bei(const char* s, int i, int n) { if (n >= 0 ? i >= n : !s[i]) return 0; uint32_t cp; return utf8_lesen(s, i, n, &cp); }
/* Anfang des naechsten / vorherigen Zeichens (byteweise sicher, auch mitten in einer Folge) */
static inline int utf8_weiter(const char* s, int i, int n) { int l = utf8_laenge_bei(s, i, n); return i + (l ? l : 0); }
static inline int utf8_zurueck(const char* s, int i) {
    if (i <= 0) return 0;
    int j = i - 1, k = 0;
    while (j > 0 && k < 3 && utf8_folge((unsigned char)s[j])) { j--; k++; }
    uint32_t cp; int l = utf8_lesen(s, j, i, &cp);
    return j + l == i ? j : i - 1;
}
/* Auf einen Zeichenanfang zuruecksetzen (i liegt evtl. mitten in einer Folge) */
static inline int utf8_anfang(const char* s, int i) {
    if (i <= 0) return 0;
    int j = i, k = 0;
    while (j > 0 && k < 3 && utf8_folge((unsigned char)s[j])) { j--; k++; }
    if (j == i) return i;
    uint32_t cp; int l = utf8_lesen(s, j, -1, &cp);
    return j + l > i ? j : i;
}
/* Anzahl UTF-16-Einheiten (wie JavaScript zaehlt) fuer s[0..bytes) */
static inline int utf8_u16_laenge(const char* s, int bytes) {
    int u = 0; for (int i = 0; i < bytes && s[i]; ) { uint32_t cp; int l = utf8_lesen(s, i, bytes, &cp); u += cp >= 0x10000 ? 2 : 1; i += l; }
    return u;
}
/* Byte-Offset zum UTF-16-Index u (begrenzt auf das Ende) */
static inline int utf8_byte_von_u16(const char* s, int u) {
    int i = 0, k = 0;
    while (s[i] && k < u) { uint32_t cp; int l = utf8_lesen(s, i, -1, &cp); k += cp >= 0x10000 ? 2 : 1; i += l; }
    return i;
}
#endif
