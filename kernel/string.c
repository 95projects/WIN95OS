/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "string.h"

/* memset/memcpy mit "rep stosb/movsb": auf modernen CPUs (ERMS/FSRM, auch AMD Zen)
 * kopiert/fuellt das Microcode-beschleunigt in grossen Bloecken statt Byte fuer Byte.
 * Wichtig fuer hohe Bildschirmaufloesungen (Zeichenpuffer ist dort 8-33 MB gross).
 * Setzt DF=0 voraus (ABI-Vorgabe, im Kernel nirgends anders). */
void* memset(void* dest, int val, size_t count) {
    void* d = dest;
    __asm__ volatile("rep stosb" : "+D"(d), "+c"(count) : "a"((uint8_t)val) : "memory");
    return dest;
}

void* memcpy(void* dest, const void* src, size_t count) {
    void* d = dest; const void* s = src;
    __asm__ volatile("rep movsb" : "+D"(d), "+S"(s), "+c"(count) : : "memory");
    return dest;
}

/* Wie memcpy(), aber sicher bei sich UEBERLAPPENDEN Bereichen —
 * gebraucht z.B. von tcp_lesen() beim Entfernen bereits gelesener
 * Bytes vom Anfang eines Puffers (Quelle und Ziel ueberlappen dort
 * absichtlich). memcpy() vorwaerts kopieren wuerde bei dest < src
 * bereits verschobene Quellbytes ueberschreiben, bevor sie gelesen
 * wurden — deshalb hier je nach Richtung vorwaerts oder rueckwaerts
 * kopieren. */
void* memmove(void* dest, const void* src, size_t count) {
    uint8_t* d = (uint8_t*)dest;
    const uint8_t* s = (const uint8_t*)src;
    if (d == s || count == 0) return dest;
    if (d < s) {
        void* dd = d; const void* ss = s; size_t n = count;
        __asm__ volatile("rep movsb" : "+D"(dd), "+S"(ss), "+c"(n) : : "memory");
    } else {
        for (size_t i = count; i > 0; i--) d[i - 1] = s[i - 1];
    }
    return dest;
}

int memcmp(const void* a, const void* b, size_t count) {
    const uint8_t* pa = (const uint8_t*)a;
    const uint8_t* pb = (const uint8_t*)b;
    for (size_t i = 0; i < count; i++) {
        if (pa[i] != pb[i]) return pa[i] - pb[i];
    }
    return 0;
}

size_t strlen(const char* str) {
    size_t len = 0;
    while (str[len]) len++;
    return len;
}

char* strcpy(char* dest, const char* src) {
    char* d = dest;
    while ((*d++ = *src++));
    return dest;
}

int strcmp(const char* a, const char* b) {
    while (*a && *a == *b) { a++; b++; }
    return *(unsigned char*)a - *(unsigned char*)b;
}

/* Sucht "nadel" innerhalb "heuhaufen" — Standard-strstr()-Verhalten:
 * leere Nadel findet sofort (Treffer an Position 0), kein Treffer
 * gibt 0 zurueck. Ergaenzt fuer die mbedTLS-Anbindung (Phase 11) —
 * PEM-Textsuche nach "-----BEGIN..." braucht das —, aber allgemein
 * nuetzlich genug fuer string.h, nicht nur dort. */
char* strstr(const char* heuhaufen, const char* nadel) {
    if (!*nadel) return (char*)heuhaufen;
    for (; *heuhaufen; heuhaufen++) {
        const char* h = heuhaufen;
        const char* n = nadel;
        while (*h && *n && *h == *n) { h++; n++; }
        if (!*n) return (char*)heuhaufen;
    }
    return 0;
}

/* Sucht das erste Vorkommen von "gesucht" in "text" — findet auch
 * das abschliessende NUL-Byte, wenn gesucht==0 ist (Standard-
 * strchr()-Verhalten). Ergaenzt fuer die mbedTLS-Anbindung
 * (Phase 11) — X.509-Textverarbeitung braucht das. */
char* strchr(const char* text, int gesucht) {
    while (*text) {
        if (*text == (char)gesucht) return (char*)text;
        text++;
    }
    return (gesucht == 0) ? (char*)text : 0;
}
