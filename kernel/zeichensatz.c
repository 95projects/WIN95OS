/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Zeichensaetze fuer den Browser (Nov 2026).
 *
 * Der DOM haelt Text als UTF-8. Alles, was geladen wird (Seiten, Skripte, Stylesheets, Frames), kommt hier durch:
 *   1. Byte-Order-Mark: UTF-8 (wird entfernt), UTF-16 LE/BE (wird umgesetzt)
 *   2. Zeichensatz aus dem Content-Type-Kopf, sonst (nur HTML) aus <meta charset> / <meta http-equiv> in den ersten 1024 Byte
 *   3. UTF-8 (erklaert oder nicht): gueltig -> unveraendert. Ungueltig + erklaert: ungueltige Bytes -> U+FFFD.
 *      Ungueltig + nicht erklaert: wie Chromium mit deutscher Spracheinstellung als windows-1252 gelesen.
 *   4. Einbyte-Zeichensaetze (windows-125x, ISO-8859-x, KOI8, IBM866, macintosh): Tabelle -> UTF-8.
 * Nicht unterstuetzt: Mehrbyte-Zeichensaetze fuer Ostasien (Shift_JIS, EUC-JP, ISO-2022-JP, GBK/GB18030, Big5, EUC-KR) --
 * solche Seiten werden als UTF-8 bzw. windows-1252 gelesen und zeigen falsche Zeichen (dokumentierte Grenze; die
 * Tabellen braeuchten je 40-50 KB). */
#include "zeichensatz.h"
#include "utf8.h"
#include "heap.h"
#include "string.h"

#include "zeichensatz_tab.h"

int html_unicode_nach_latin1(unsigned long cp);

static char klein(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

/* Bezeichnung -> Tabelle; 1 = utf-8, 2 = utf-16le, 3 = utf-16be, 0 = unbekannt/nicht unterstuetzt; *t = Einbyte-Tabelle */
static int zs_name(const char* n, const uint16_t** t) {
    char k[32]; int l = 0;
    while (*n == ' ' || *n == '"' || *n == '\'') n++;
    while (n[l] && n[l] != ';' && n[l] != '"' && n[l] != '\'' && n[l] != ' ' && n[l] != '>' && n[l] != '/' && n[l] != ',' && l < 31) { k[l] = klein(n[l]); l++; }
    k[l] = 0;
    *t = 0;
    if (!k[0]) return 0;
    if (!strcmp(k, "utf-8") || !strcmp(k, "utf8") || !strcmp(k, "unicode-1-1-utf-8") || !strcmp(k, "x-unicode20utf8")) return 1;
    if (!strcmp(k, "utf-16le") || !strcmp(k, "utf-16") || !strcmp(k, "unicode") || !strcmp(k, "ucs-2")) return 2;
    if (!strcmp(k, "utf-16be")) return 3;
    /* WHATWG: latin1/ascii/iso-8859-1 bedeuten windows-1252 */
    static const struct { const char* a; const char* n; } ALIAS[] = {
        { "us-ascii", "windows-1252" }, { "ascii", "windows-1252" }, { "iso-8859-1", "windows-1252" }, { "iso8859-1", "windows-1252" },
        { "iso_8859-1", "windows-1252" }, { "latin1", "windows-1252" }, { "l1", "windows-1252" }, { "cp1252", "windows-1252" },
        { "x-cp1252", "windows-1252" }, { "cp819", "windows-1252" }, { "ibm819", "windows-1252" },
        { "iso8859-2", "iso-8859-2" }, { "latin2", "iso-8859-2" }, { "cp1250", "windows-1250" }, { "x-cp1250", "windows-1250" },
        { "cp1251", "windows-1251" }, { "x-cp1251", "windows-1251" }, { "koi8", "koi8-r" }, { "koi", "koi8-r" }, { "koi8_r", "koi8-r" },
        { "cp866", "ibm866" }, { "866", "ibm866" }, { "iso8859-5", "iso-8859-5" }, { "cyrillic", "iso-8859-5" },
        { "iso8859-7", "iso-8859-7" }, { "greek", "iso-8859-7" }, { "cp1253", "windows-1253" },
        { "iso8859-9", "windows-1254" }, { "iso-8859-9", "windows-1254" }, { "latin5", "windows-1254" }, { "cp1254", "windows-1254" },
        { "iso8859-15", "iso-8859-15" }, { "latin9", "iso-8859-15" }, { "cp1257", "windows-1257" }, { "cp1255", "windows-1255" },
        { "iso-8859-8-i", "iso-8859-8" }, { "hebrew", "iso-8859-8" }, { "cp1256", "windows-1256" }, { "arabic", "iso-8859-6" },
        { "tis-620", "windows-874" }, { "iso-8859-11", "windows-874" }, { "mac", "macintosh" }, { "x-mac-roman", "macintosh" },
        { 0, 0 } };
    const char* ziel = k;
    for (int i = 0; ALIAS[i].a; i++) if (!strcmp(k, ALIAS[i].a)) { ziel = ALIAS[i].n; break; }
    for (int i = 0; ZS_TAB[i].name; i++) if (!strcmp(ziel, ZS_TAB[i].name)) { *t = ZS_TAB[i].t; return 4; }
    return 0;
}

/* "charset=" in einem Content-Type-Wert oder ganzem Kopfblock; 1 = gefunden */
static int charset_suchen(const char* s, int n, char* out, int max) {
    for (int i = 0; i + 8 <= n; i++) {
        if (klein(s[i]) == 'c' && klein(s[i + 1]) == 'h' && klein(s[i + 2]) == 'a' && klein(s[i + 3]) == 'r' && klein(s[i + 4]) == 's' &&
            klein(s[i + 5]) == 'e' && klein(s[i + 6]) == 't') {
            int j = i + 7; while (j < n && s[j] == ' ') j++;
            if (j >= n || s[j] != '=') continue;
            j++; while (j < n && (s[j] == ' ' || s[j] == '"' || s[j] == '\'')) j++;
            int k = 0; while (j < n && k < max - 1 && s[j] != '"' && s[j] != '\'' && s[j] != ';' && s[j] != ' ' && s[j] != '>' && s[j] != '\r' && s[j] != '\n') out[k++] = s[j++];
            out[k] = 0;
            return k > 0;
        }
    }
    return 0;
}

int zs_aus_kopf(const char* kopf, char* out, int max) {
    out[0] = 0;
    if (!kopf) return 0;
    for (const char* z = kopf; *z; ) {
        const char* e = z; while (*e && *e != '\n') e++;
        if ((e - z) > 13 && klein(z[0]) == 'c' && klein(z[1]) == 'o' && klein(z[7]) == '-' && klein(z[8]) == 't' && klein(z[12]) == ':')
            return charset_suchen(z, (int)(e - z), out, max);
        z = *e ? e + 1 : e;
    }
    return 0;
}

/* <meta charset=...> bzw. <meta http-equiv=content-type content="...charset=..."> in den ersten 1024 Byte */
static int meta_suchen(const char* b, int len, char* out, int max) {
    int n = len < 1024 ? len : 1024;
    for (int i = 0; i + 6 < n; i++) {
        if (b[i] != '<' || klein(b[i + 1]) != 'm' || klein(b[i + 2]) != 'e' || klein(b[i + 3]) != 't' || klein(b[i + 4]) != 'a') continue;
        int e = i; while (e < len && b[e] != '>') e++;
        if (charset_suchen(b + i, e - i, out, max)) return 1;
    }
    return 0;
}

static int gueltig_utf8(const char* b, int len, int* hat_mehr) {
    *hat_mehr = 0;
    for (int i = 0; i < len; ) {
        if ((unsigned char)b[i] < 0x80) { i++; continue; }
        uint32_t cp; int l = utf8_lesen(b, i, len, &cp);
        if (cp == 0xFFFD && l == 1) return 0;
        *hat_mehr = 1; i += l;
    }
    return 1;
}

char* zs_nach_utf8(char* b, int len, int* nlen, const char* charset, int html) {
    *nlen = len;
    if (!b || len <= 0) return b;
    const unsigned char* u = (const unsigned char*)b;
    int art = 0; const uint16_t* tab = 0;
    int start = 0;
    if (len >= 3 && u[0] == 0xEF && u[1] == 0xBB && u[2] == 0xBF) { art = 1; start = 3; }
    else if (len >= 2 && u[0] == 0xFF && u[1] == 0xFE) { art = 2; start = 2; }
    else if (len >= 2 && u[0] == 0xFE && u[1] == 0xFF) { art = 3; start = 2; }
    if (!art && charset && charset[0]) art = zs_name(charset, &tab);
    if (!art && html) { char m[40]; if (meta_suchen(b, len, m, sizeof m)) art = zs_name(m, &tab); }
    if (art == 2 || art == 3) {                                       /* UTF-16 -> UTF-8 */
        int n16 = (len - start) / 2;
        char* o = (char*)kmalloc((size_t)n16 * 3 + 8); if (!o) return b;
        int k = 0;
        for (int i = 0; i < n16; i++) {
            const unsigned char* p = u + start + i * 2;
            uint32_t c = art == 2 ? (uint32_t)(p[0] | (p[1] << 8)) : (uint32_t)((p[0] << 8) | p[1]);
            if (c >= 0xD800 && c <= 0xDBFF && i + 1 < n16) {
                const unsigned char* q = p + 2; uint32_t d = art == 2 ? (uint32_t)(q[0] | (q[1] << 8)) : (uint32_t)((q[0] << 8) | q[1]);
                if (d >= 0xDC00 && d <= 0xDFFF) { c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00); i++; }
            }
            if (c == 0) c = 0xFFFD;
            k += utf8_schreiben(c, o + k);
        }
        o[k] = 0; kfree(b); *nlen = k; return o;
    }
    if (art == 4 && tab) {                                            /* Einbyte-Zeichensatz */
        int mehr = 0; for (int i = 0; i < len; i++) if (u[i] >= 0x80) mehr++;
        if (!mehr) return b;
        char* o = (char*)kmalloc((size_t)len + (size_t)mehr * 2 + 8); if (!o) return b;
        int k = 0;
        for (int i = 0; i < len; i++) { if (u[i] < 0x80) o[k++] = (char)u[i]; else k += utf8_schreiben(tab[u[i] - 0x80], o + k); }
        o[k] = 0; kfree(b); *nlen = k; return o;
    }
    /* UTF-8 (erklaert, per BOM oder nicht erklaert) */
    int mehrb;
    if (gueltig_utf8(b + start, len - start, &mehrb)) {
        if (start) { memmove(b, b + start, (size_t)(len - start)); b[len - start] = 0; *nlen = len - start; }
        return b;
    }
    char* o = (char*)kmalloc((size_t)len * 3 + 8); if (!o) return b;
    int k = 0;
    if (art == 1) {                                                   /* erklaert UTF-8: ungueltige Bytes -> U+FFFD */
        for (int i = start; i < len; ) { uint32_t cp; int l = utf8_lesen(b, i, len, &cp); if (cp == 0xFFFD && l == 1) k += utf8_schreiben(0xFFFD, o + k); else { memcpy(o + k, b + i, (size_t)l); k += l; } i += l; }
    } else {                                                          /* nicht erklaert und kein gueltiges UTF-8: windows-1252 */
        for (int i = 0; i < len; i++) { if (u[i] < 0x80) o[k++] = (char)u[i]; else k += utf8_schreiben(ZS_windows_1252[u[i] - 0x80], o + k); }
    }
    o[k] = 0; kfree(b); *nlen = k; return o;
}

int zs_latin1_nach_utf8(const char* s, char* o, int max) {
    int k = 0;
    for (int i = 0; s && s[i]; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) { if (k + 1 >= max) break; o[k++] = (char)c; }
        else { if (k + 3 >= max) break; k += utf8_schreiben(c == 0x80 ? 0x20AC : c, o + k); }
    }
    if (max > 0) o[k] = 0;
    return k;
}

int zs_utf8_nach_latin1(const char* s, char* o, int max) {
    int k = 0;
    for (int i = 0; s && s[i] && k < max - 1; ) {
        uint32_t cp; int l = utf8_lesen(s, i, -1, &cp); i += l;
        if (cp < 0x80) o[k++] = (char)cp;
        else { int r = html_unicode_nach_latin1(cp); if (r >= 0) o[k++] = (char)r; }
    }
    if (max > 0) o[k] = 0;
    return k;
}

int zs_ist_utf8_mehrbyte(const char* s) { int m; return gueltig_utf8(s, (int)strlen(s), &m) && m; }
