/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * maillib.h — E-Mail-Bibliothek fuer Win95OS (Header-only, ohne libc).
 *
 *   Teil 1: Hilfen (Base64, Quoted-Printable, UTF-8/Latin-1, modifiziertes UTF-7)
 *   Teil 2: Nachrichten lesen (Kopfzeilen, RFC 2047, MIME-Baum, HTML -> Text, Anhaenge)
 *   Teil 3: Transport + IMAP-Client
 *   Teil 4: SMTP-Client + Nachricht bauen
 *
 * Der Transport ist austauschbar (ml_tr): im Betriebssystem laeuft er ueber netz_*() mit TLS, in den Host-Tests
 * ueber einen normalen Socket. Alle Texte, die der Benutzer sieht, werden nach Latin-1 gewandelt (so ist die Schrift).
 * Die Bibliothek benutzt nur memcpy/memset/memmove (vom Programm bereitzustellen).
 */
#ifndef MAILLIB_H
#define MAILLIB_H

#include <stdint.h>
#include <stddef.h>

void* memcpy(void* d, const void* s, size_t n);
void* memmove(void* d, const void* s, size_t n);
void* memset(void* d, int c, size_t n);

/* ═══════════════════════ Teil 1: Hilfen ═══════════════════════ */

static int ml_len(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void ml_kopie(char* d, const char* s, int max) { int i = 0; if (max <= 0) return; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static void ml_anh(char* d, const char* s, int max) { int n = ml_len(d), i = 0; while (s[i] && n < max - 1) d[n++] = s[i++]; d[n] = 0; }
static void ml_anh_zahl(char* d, uint64_t v, int max) { char t[24]; int l = 0; if (!v) t[l++] = '0'; while (v) { t[l++] = (char)('0' + v % 10); v /= 10; } char o[24]; int p = 0; while (l) o[p++] = t[--l]; o[p] = 0; ml_anh(d, o, max); }
static int ml_klein(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
static int ml_gleich_ci(const char* a, const char* b) { while (*a && *b) { if (ml_klein((uint8_t)*a) != ml_klein((uint8_t)*b)) return 0; a++; b++; } return *a == *b; }
static int ml_beginnt_ci(const char* s, const char* pre) { while (*pre) { if (!*s || ml_klein((uint8_t)*s) != ml_klein((uint8_t)*pre)) return 0; s++; pre++; } return 1; }
static const char* ml_suche_ci(const char* h, const char* n) {
    int nl = ml_len(n);
    if (!nl) return h;
    for (; *h; h++) if (ml_beginnt_ci(h, n)) return h;
    return 0;
}
static int ml_ist_leer(int c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
static int ml_hex(int c) { if (c >= '0' && c <= '9') return c - '0'; if (c >= 'a' && c <= 'f') return c - 'a' + 10; if (c >= 'A' && c <= 'F') return c - 'A' + 10; return -1; }

/* ── Base64 ── */
static int ml_b64_wert(int c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
}
/* Rueckgabe: Laenge der Ausgabe; ueberspringt Zeichen ausserhalb des Alphabets (Zeilenumbrueche), stoppt bei '=' */
static size_t ml_b64_dek(const uint8_t* in, size_t n, uint8_t* out, size_t cap) {
    size_t o = 0; uint32_t acc = 0; int bits = 0;
    for (size_t i = 0; i < n; i++) {
        if (in[i] == '=') break;
        int v = ml_b64_wert(in[i]);
        if (v < 0) continue;
        acc = (acc << 6) | (uint32_t)v; bits += 6;
        if (bits >= 8) { bits -= 8; if (o < cap) out[o] = (uint8_t)(acc >> bits); o++; }
    }
    return o < cap ? o : cap;
}
/* zeilen: 1 = alle 76 Zeichen CRLF einfuegen, am Ende kein CRLF. Rueckgabe: Laenge (ohne NUL); NUL wird angehaengt */
static size_t ml_b64_kod(const uint8_t* in, size_t n, char* out, size_t cap, int zeilen) {
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t o = 0; int sp = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16; int k = 1;
        if (i + 1 < n) { v |= (uint32_t)in[i + 1] << 8; k = 2; }
        if (i + 2 < n) { v |= in[i + 2]; k = 3; }
        if (zeilen && sp >= 76) { if (o + 2 >= cap) break; out[o++] = '\r'; out[o++] = '\n'; sp = 0; }
        if (o + 4 >= cap) break;
        out[o++] = T[(v >> 18) & 63]; out[o++] = T[(v >> 12) & 63];
        out[o++] = k > 1 ? T[(v >> 6) & 63] : '='; out[o++] = k > 2 ? T[v & 63] : '=';
        sp += 4;
    }
    if (cap) out[o < cap ? o : cap - 1] = 0;
    return o;
}

/* ── Quoted-Printable (kopfmodus: '_' = Leerzeichen) ── */
static size_t ml_qp_dek(const uint8_t* in, size_t n, uint8_t* out, size_t cap, int kopfmodus) {
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        uint8_t c = in[i];
        if (c == '=' && i + 1 < n) {
            if (in[i + 1] == '\r' && i + 2 < n && in[i + 2] == '\n') { i += 2; continue; }   /* weicher Umbruch */
            if (in[i + 1] == '\n') { i += 1; continue; }
            if (i + 2 < n) {
                int h = ml_hex(in[i + 1]), l = ml_hex(in[i + 2]);
                if (h >= 0 && l >= 0) { if (o < cap) out[o] = (uint8_t)(h * 16 + l); o++; i += 2; continue; }
            }
        }
        if (kopfmodus && c == '_') c = ' ';
        if (o < cap) out[o] = c;
        o++;
    }
    return o < cap ? o : cap;
}

/* ── Zeichensaetze -> Latin-1 (die Schrift kennt 32-126, 128 = Euro, 160-255) ── */
static const char ML_LATX[] = "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIi??JjKk?LlLlLl??LlNnNnNn???OoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";

/* Unicode-Zeichen als Latin-1 an out anhaengen (kann mehrere Zeichen sein) */
static void ml_cp_ausgeben(uint32_t cp, char* out, size_t* o, size_t cap) {
    const char* r = 0; char one[2] = { 0, 0 };
    if (cp < 0x80) { one[0] = (char)cp; r = one; if (cp < 32 && cp != '\n' && cp != '\t' && cp != '\r') r = ""; }
    else if (cp == 0xA0 || cp == 0x2007 || cp == 0x202F || (cp >= 0x2000 && cp <= 0x200A)) r = " ";
    else if (cp >= 0xA1 && cp <= 0xFF) { one[0] = (char)cp; r = one; }
    else if (cp >= 0x80 && cp < 0xA0) r = "";
    else if (cp >= 0x100 && cp < 0x180) { one[0] = ML_LATX[cp - 0x100]; r = one; }
    else if (cp == 0x20AC) { one[0] = (char)0x80; r = one; }
    else if (cp == 0x2013 || cp == 0x2014 || cp == 0x2212 || cp == 0x2010 || cp == 0x2011) r = "-";
    else if (cp == 0x2018 || cp == 0x2019 || cp == 0x201A || cp == 0x2032) r = "'";
    else if (cp == 0x201C || cp == 0x201D || cp == 0x201E || cp == 0x2033) r = "\"";
    else if (cp == 0x2022 || cp == 0x25CF || cp == 0x25AA) r = "*";
    else if (cp == 0x2026) r = "...";
    else if (cp == 0x2122) r = "(TM)";
    else if (cp == 0x2192) r = "->";
    else if (cp == 0x2190) r = "<-";
    else if (cp == 0x200B || cp == 0x200C || cp == 0x200D || cp == 0xFEFF || cp == 0x200E || cp == 0x200F || cp == 0x2060 || cp == 0x00AD) r = "";
    else if (cp >= 0x1F000) r = "";           /* Emoji: weglassen */
    else r = "?";
    for (; *r; r++) { if (*o + 1 < cap) out[*o] = *r; (*o)++; }
}

/* UTF-8 -> Latin-1; Rueckgabe: Laenge (ohne NUL), NUL angehaengt. Ungueltige Folgen -> '?' */
static size_t ml_utf8_latin1(const uint8_t* in, size_t n, char* out, size_t cap) {
    size_t o = 0;
    for (size_t i = 0; i < n; ) {
        uint32_t c = in[i];
        if (c < 0x80) { ml_cp_ausgeben(c, out, &o, cap); i++; continue; }
        int k = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : -1;
        if (k < 0) { ml_cp_ausgeben('?', out, &o, cap); i++; continue; }
        uint32_t cp = c & (k == 1 ? 0x1F : k == 2 ? 0x0F : 0x07); int ok = 1;
        for (int j = 1; j <= k; j++) {
            if (i + (size_t)j >= n || (in[i + (size_t)j] & 0xC0) != 0x80) { ok = 0; break; }
            cp = (cp << 6) | (in[i + (size_t)j] & 0x3F);
        }
        if (!ok) { ml_cp_ausgeben('?', out, &o, cap); i++; continue; }
        ml_cp_ausgeben(cp, out, &o, cap);
        i += (size_t)k + 1;
    }
    if (cap) out[o < cap ? o : cap - 1] = 0;
    return o < cap ? o : (cap ? cap - 1 : 0);
}
/* Latin-1 -> UTF-8 (fuer Senden); Rueckgabe: Laenge */
static size_t ml_latin1_utf8(const uint8_t* in, size_t n, uint8_t* out, size_t cap) {
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        uint32_t c = in[i];
        if (c == 0x80) c = 0x20AC;
        else if (c >= 0x81 && c < 0xA0) c = '?';
        if (c < 0x80) { if (o < cap) out[o] = (uint8_t)c; o++; }
        else if (c < 0x800) { if (o + 1 < cap) { out[o] = (uint8_t)(0xC0 | (c >> 6)); out[o + 1] = (uint8_t)(0x80 | (c & 0x3F)); } o += 2; }
        else { if (o + 2 < cap) { out[o] = (uint8_t)(0xE0 | (c >> 12)); out[o + 1] = (uint8_t)(0x80 | ((c >> 6) & 0x3F)); out[o + 2] = (uint8_t)(0x80 | (c & 0x3F)); } o += 3; }
    }
    return o < cap ? o : cap;
}
static const uint8_t ML_CP1252[32] = { 0x80, '?', '\'', 'f', '"', 0x2E, '+', '+', '^', '%', 'S', '<', 'O', '?', 'Z', '?', '?', '\'', '\'', '"', '"', '*', '-', '-', '~', '?', 's', '>', 'o', '?', 'z', 'Y' };
/* Bytes im Zeichensatz cs -> Latin-1 */
static size_t ml_zeichensatz_latin1(const char* cs, const uint8_t* in, size_t n, char* out, size_t cap) {
    if (ml_gleich_ci(cs, "utf-8") || ml_gleich_ci(cs, "utf8")) return ml_utf8_latin1(in, n, out, cap);
    int cp1252 = ml_beginnt_ci(cs, "windows-1252") || ml_gleich_ci(cs, "cp1252");
    int l9 = ml_gleich_ci(cs, "iso-8859-15") || ml_gleich_ci(cs, "latin9");
    int l1 = ml_beginnt_ci(cs, "iso-8859-1") || ml_gleich_ci(cs, "latin1") || ml_gleich_ci(cs, "us-ascii") || ml_gleich_ci(cs, "ascii") || cs[0] == 0 || cp1252 || l9;
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        uint8_t c = in[i]; uint8_t r = c;
        if (c >= 0x80) {
            if (!l1 || ml_beginnt_ci(cs, "iso-8859-1") == 2) r = '?';
            else if (cp1252 && c == 0x85) { if (o + 3 < cap) { out[o] = '.'; out[o + 1] = '.'; out[o + 2] = '.'; } o += 3; continue; }
            else if (cp1252 && c < 0xA0) r = ML_CP1252[c - 0x80];
            else if (c < 0xA0) r = '?';
            else if (l9) { if (c == 0xA4) r = 0x80; else if (c == 0xA6) r = 'S'; else if (c == 0xA8) r = 's'; else if (c == 0xB4) r = 'Z'; else if (c == 0xB8) r = 'z'; else if (c == 0xBC || c == 0xBD) r = 'O'; else if (c == 0xBE) r = 'Y'; }
        } else if (c < 32 && c != '\n' && c != '\t' && c != '\r') r = ' ';
        if (o + 1 < cap) out[o] = (char)r;
        o++;
    }
    if (cap) out[o < cap ? o : cap - 1] = 0;
    return o < cap ? o : (cap ? cap - 1 : 0);
}

/* ── modifiziertes UTF-7 (IMAP-Ordnernamen): "&AOQ-" -> Latin-1 ── */
static void ml_mutf7_dek(const char* in, char* out, int max) {
    int o = 0;
    for (int i = 0; in[i] && o < max - 1; ) {
        if (in[i] != '&') { out[o++] = in[i++]; continue; }
        if (in[i + 1] == '-') { out[o++] = '&'; i += 2; continue; }
        i++;
        uint32_t acc = 0; int bits = 0; uint32_t hi = 0;
        while (in[i] && in[i] != '-') {
            int c = in[i], v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == ',' ? 63 : -1;
            i++;
            if (v < 0) continue;
            acc = (acc << 6) | (uint32_t)v; bits += 6;
            if (bits >= 16) {
                bits -= 16; uint32_t u = (acc >> bits) & 0xFFFF;
                if (u >= 0xD800 && u < 0xDC00) { hi = u; continue; }
                uint32_t cp = u;
                if (u >= 0xDC00 && u < 0xE000 && hi) { cp = 0x10000 + ((hi - 0xD800) << 10) + (u - 0xDC00); hi = 0; }
                size_t oo = (size_t)o; ml_cp_ausgeben(cp, out, &oo, (size_t)max); o = (int)(oo < (size_t)max - 1 ? oo : (size_t)max - 1);
            }
        }
        if (in[i] == '-') i++;
    }
    out[o] = 0;
}

/* ═══════════════════════ Teil 2: Nachrichten lesen ═══════════════════════ */

/* Kopfblock einer Nachricht/eines Teils: Ende der Kopfzeilen (Anfang des Rumpfs) suchen */
static size_t ml_kopf_ende(const uint8_t* p, size_t n, size_t* rumpf) {
    for (size_t i = 0; i < n; i++) {
        if (p[i] == '\n') {
            if (i + 1 < n && p[i + 1] == '\n') { *rumpf = i + 2; return i + 1; }
            if (i + 2 < n && p[i + 1] == '\r' && p[i + 2] == '\n') { *rumpf = i + 3; return i + 1; }
        }
    }
    *rumpf = n; return n;
}

/* Wert der Kopfzeile name (ohne ':'), Fortsetzungszeilen zusammengefasst. Rueckgabe: 1 = gefunden */
static int ml_hdr_hole(const uint8_t* h, size_t n, const char* name, char* out, int max) {
    int nl = ml_len(name);
    size_t i = 0;
    while (i < n) {
        size_t z = i, e = i;
        while (e < n && h[e] != '\n') e++;
        size_t nx = e < n ? e + 1 : n;
        int treffer = 0;
        if ((size_t)nl + 1 <= e - z) {
            treffer = 1;
            for (int k = 0; k < nl; k++) if (ml_klein(h[z + (size_t)k]) != ml_klein((uint8_t)name[k])) { treffer = 0; break; }
            if (treffer && h[z + (size_t)nl] != ':') treffer = 0;
        }
        if (treffer) {
            int o = 0; size_t a = z + (size_t)nl + 1;
            for (;;) {
                size_t le = e; if (le > a && h[le - 1] == '\r') le--;
                while (a < le && (h[a] == ' ' || h[a] == '\t')) a++;
                if (o > 0 && o < max - 1) out[o++] = ' ';
                for (; a < le && o < max - 1; a++) out[o++] = (char)h[a];
                if (nx < n && (h[nx] == ' ' || h[nx] == '\t')) {
                    a = nx; e = nx; while (e < n && h[e] != '\n') e++;
                    nx = e < n ? e + 1 : n;
                    continue;
                }
                break;
            }
            while (o > 0 && out[o - 1] == ' ') o--;
            out[o] = 0;
            return 1;
        }
        i = nx;
    }
    if (max > 0) out[0] = 0;
    return 0;
}

/* RFC 2047: "=?UTF-8?B?...?=" und "=?ISO-8859-1?Q?...?=" im Kopfwert -> Latin-1 */
static void ml_hdr_dek(const char* in, char* out, int max) {
    int o = 0; int letztes_wort = 0;
    for (int i = 0; in[i] && o < max - 1; ) {
        if (in[i] == '=' && in[i + 1] == '?') {
            int a = i + 2, b = a; while (in[b] && in[b] != '?') b++;
            if (in[b] == '?' && (in[b + 1] == 'B' || in[b + 1] == 'b' || in[b + 1] == 'Q' || in[b + 1] == 'q') && in[b + 2] == '?') {
                int ds = b + 3, de = ds; while (in[de] && !(in[de] == '?' && in[de + 1] == '=')) de++;
                if (in[de] == '?') {
                    char cs[40]; int cl = b - a; if (cl > 39) cl = 39;
                    for (int k = 0; k < cl; k++) cs[k] = in[a + k];
                    cs[cl] = 0;
                    { char* st = cs; for (int k = 0; cs[k]; k++) if (cs[k] == '*') { cs[k] = 0; break; } (void)st; }
                    static uint8_t rb[1200]; size_t rn;
                    size_t dl = (size_t)(de - ds);
                    if (dl > 1100) dl = 1100;
                    if (in[b + 1] == 'B' || in[b + 1] == 'b') rn = ml_b64_dek((const uint8_t*)in + ds, dl, rb, sizeof rb);
                    else rn = ml_qp_dek((const uint8_t*)in + ds, dl, rb, sizeof rb, 1);
                    if (letztes_wort) { /* Leerraum zwischen zwei kodierten Woertern entfernen */
                        while (o > 0 && out[o - 1] == ' ') o--;
                    }
                    static char tmp[1300];
                    size_t tl = ml_zeichensatz_latin1(cs, rb, rn, tmp, sizeof tmp);
                    for (size_t k = 0; k < tl && o < max - 1; k++) out[o++] = tmp[k];
                    i = de + 2; letztes_wort = 1;
                    /* nur Leerraum bis zum naechsten kodierten Wort ueberspringen */
                    int j = i; while (in[j] == ' ' || in[j] == '\t') j++;
                    if (in[j] == '=' && in[j + 1] == '?') i = j;
                    continue;
                }
            }
        }
        letztes_wort = 0;
        out[o++] = in[i++];
    }
    out[o] = 0;
}

/* Parameter aus "multipart/mixed; boundary="x"; charset=utf-8" holen (inkl. RFC 2231: name*=UTF-8''..., name*0=..) */
static int ml_param_hole(const char* wert, const char* name, char* out, int max) {
    int nl = ml_len(name), o = 0, gefunden = 0, kodiert = 0;
    char cs[40]; cs[0] = 0;
    static char roh[600]; int rl = 0;
    const char* p = wert;
    while (*p && *p != ';') p++;
    while (*p) {
        p++;                                      /* ';' */
        while (*p == ' ' || *p == '\t') p++;
        const char* ns = p; while (*p && *p != '=' && *p != ';') p++;
        int nlen = (int)(p - ns);
        while (nlen > 0 && (ns[nlen - 1] == ' ' || ns[nlen - 1] == '\t')) nlen--;
        int stern = 0, teil = -1;
        int bl = nlen;
        if (nlen > 0 && ns[nlen - 1] == '*') { stern = 1; bl = nlen - 1; }
        { int k = bl; while (k > 0 && ns[k - 1] >= '0' && ns[k - 1] <= '9') k--; if (k < bl && k > 0 && ns[k - 1] == '*') { teil = 0; for (int q = k; q < bl; q++) teil = teil * 10 + (ns[q] - '0'); bl = k - 1; } }
        int passt = (bl == nl);
        for (int k = 0; passt && k < nl; k++) if (ml_klein((uint8_t)ns[k]) != ml_klein((uint8_t)name[k])) passt = 0;
        char tmp[300]; int tl = 0;
        if (*p == '=') {
            p++;
            while (*p == ' ' || *p == '\t') p++;
            if (*p == '"') { p++; while (*p && *p != '"') { if (*p == '\\' && p[1]) p++; if (tl < 299) tmp[tl++] = *p; p++; } if (*p == '"') p++; }
            else { while (*p && *p != ';' && *p != ' ' && *p != '\t') { if (tl < 299) tmp[tl++] = *p; p++; } }
        }
        tmp[tl] = 0;
        if (passt) {
            gefunden = 1;
            if (stern || teil >= 0) {
                kodiert = 1;
                const char* v = tmp;
                if ((teil < 0 || teil == 0) && stern) {
                    const char* q = v; int c1 = 0; while (*q && *q != '\'') { if (c1 < 39) cs[c1++] = *q; q++; } cs[c1] = 0;
                    if (*q == '\'') { q++; while (*q && *q != '\'') q++; if (*q == '\'') q++; v = q; }
                }
                for (; *v && rl < 590; v++) roh[rl++] = *v;
            } else {
                for (int k = 0; k < tl && o < max - 1; k++) out[o++] = tmp[k];
            }
        }
        while (*p && *p != ';') p++;
    }
    if (kodiert) {
        static uint8_t bin[600]; int bl2 = 0;
        for (int i = 0; i < rl; i++) {
            if (roh[i] == '%' && i + 2 < rl + 0 && ml_hex(roh[i + 1]) >= 0 && ml_hex(roh[i + 2]) >= 0) { bin[bl2++] = (uint8_t)(ml_hex(roh[i + 1]) * 16 + ml_hex(roh[i + 2])); i += 2; }
            else bin[bl2++] = (uint8_t)roh[i];
        }
        static char l1[700];
        size_t n = ml_zeichensatz_latin1(cs[0] ? cs : "utf-8", bin, (size_t)bl2, l1, sizeof l1);
        for (size_t k = 0; k < n && o < max - 1; k++) out[o++] = l1[k];
    }
    if (max > 0) out[o] = 0;
    return gefunden;
}

/* HTML -> Text */
static int ml_entity(const char* e, int len, uint32_t* cp) {
    static const struct { const char* n; uint32_t c; } T[] = {
        {"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}, {"nbsp", 160}, {"auml", 0xE4}, {"ouml", 0xF6}, {"uuml", 0xFC},
        {"Auml", 0xC4}, {"Ouml", 0xD6}, {"Uuml", 0xDC}, {"szlig", 0xDF}, {"euro", 0x20AC}, {"copy", 0xA9}, {"reg", 0xAE}, {"ndash", 0x2013},
        {"mdash", 0x2014}, {"hellip", 0x2026}, {"laquo", 0xAB}, {"raquo", 0xBB}, {"bull", 0x2022}, {"middot", 0xB7}, {"lsquo", 0x2018},
        {"rsquo", 0x2019}, {"ldquo", 0x201C}, {"rdquo", 0x201D}, {"eacute", 0xE9}, {"egrave", 0xE8}, {"agrave", 0xE0}, {"aacute", 0xE1},
        {"ccedil", 0xE7}, {"iacute", 0xED}, {"oacute", 0xF3}, {"uacute", 0xFA}, {"ntilde", 0xF1}, {"trade", 0x2122}, {"deg", 0xB0},
        {"plusmn", 0xB1}, {"times", 0xD7}, {"sect", 0xA7}, {"para", 0xB6}, {"pound", 0xA3}, {"yen", 0xA5}, {"cent", 0xA2}, {"ecirc", 0xEA},
        {"acirc", 0xE2}, {"ocirc", 0xF4}, {"icirc", 0xEE}, {"ucirc", 0xFB}, {"Eacute", 0xC9}, {"shy", 0xAD}, {"zwnj", 0x200C}, {"zwj", 0x200D},
        {"rarr", 0x2192}, {"larr", 0x2190}, {"frac12", 0xBD}, {"sup2", 0xB2}, {"micro", 0xB5}, {"iexcl", 0xA1}, {"iquest", 0xBF},
    };
    if (len > 1 && e[0] == '#') {
        uint32_t v = 0;
        if (e[1] == 'x' || e[1] == 'X') { for (int i = 2; i < len; i++) { int h = ml_hex(e[i]); if (h < 0) return 0; v = v * 16 + (uint32_t)h; } }
        else for (int i = 1; i < len; i++) { if (e[i] < '0' || e[i] > '9') return 0; v = v * 10 + (uint32_t)(e[i] - '0'); }
        *cp = v; return 1;
    }
    for (unsigned i = 0; i < sizeof T / sizeof T[0]; i++) {
        int k = 0; while (T[i].n[k] && k < len && T[i].n[k] == e[k]) k++;
        if (!T[i].n[k] && k == len) { *cp = T[i].c; return 1; }
    }
    return 0;
}
static void ml_txt_zeichen(char* out, size_t* o, size_t cap, int c) { if (*o + 1 < cap) out[*o] = (char)c; (*o)++; }
/* in ist Latin-1 (bereits dekodiert). Rueckgabe Laenge */
static size_t ml_html_text(const char* in, size_t n, char* out, size_t cap) {
    size_t o = 0; int leer = 1, zeilenanfang = 1, nl_count = 2;
    for (size_t i = 0; i < n; ) {
        char c = in[i];
        if (c == '<') {
            size_t e = i + 1;
            if (e + 2 < n && in[e] == '!' && in[e + 1] == '-' && in[e + 2] == '-') { size_t k = e + 3; while (k + 2 < n && !(in[k] == '-' && in[k + 1] == '-' && in[k + 2] == '>')) k++; i = k + 3 < n ? k + 3 : n; continue; }
            while (e < n && in[e] != '>') e++;
            char tag[16]; int tl = 0, schluss = 0; size_t q = i + 1;
            if (q < n && in[q] == '/') { schluss = 1; q++; }
            while (q < e && tl < 15 && ((in[q] >= 'a' && in[q] <= 'z') || (in[q] >= 'A' && in[q] <= 'Z') || (in[q] >= '0' && in[q] <= '9'))) tag[tl++] = (char)ml_klein((uint8_t)in[q++]);
            tag[tl] = 0;
            i = e < n ? e + 1 : n;
            if (!schluss && (ml_gleich_ci(tag, "style") || ml_gleich_ci(tag, "script") || ml_gleich_ci(tag, "head") || ml_gleich_ci(tag, "title"))) {
                /* bis zum passenden Schluss-Tag ueberspringen */
                for (; i + 2 < n; i++) if (in[i] == '<' && in[i + 1] == '/' && ml_beginnt_ci(in + i + 2, tag)) { while (i < n && in[i] != '>') i++; if (i < n) i++; break; }
                continue;
            }
            int blk = ml_gleich_ci(tag, "p") || ml_gleich_ci(tag, "div") || ml_gleich_ci(tag, "tr") || ml_gleich_ci(tag, "table") || ml_gleich_ci(tag, "ul") || ml_gleich_ci(tag, "ol") || ml_gleich_ci(tag, "blockquote") ||
                      (tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6' && !tag[2]) || ml_gleich_ci(tag, "pre") || ml_gleich_ci(tag, "hr") || ml_gleich_ci(tag, "section") || ml_gleich_ci(tag, "article") || ml_gleich_ci(tag, "header") || ml_gleich_ci(tag, "footer");
            if (ml_gleich_ci(tag, "br") || (blk && nl_count < 2 && (schluss || ml_gleich_ci(tag, "p") || ml_gleich_ci(tag, "hr")))) {
                if (nl_count < 2) { ml_txt_zeichen(out, &o, cap, '\n'); nl_count++; }
                zeilenanfang = 1; leer = 1;
            } else if (ml_gleich_ci(tag, "li") && !schluss) {
                if (nl_count == 0) { ml_txt_zeichen(out, &o, cap, '\n'); nl_count = 1; }
                ml_txt_zeichen(out, &o, cap, '*'); ml_txt_zeichen(out, &o, cap, ' '); nl_count = 0; zeilenanfang = 0; leer = 1;
            } else if (blk && nl_count == 0) { ml_txt_zeichen(out, &o, cap, '\n'); nl_count = 1; zeilenanfang = 1; leer = 1; }
            else if ((ml_gleich_ci(tag, "td") || ml_gleich_ci(tag, "th")) && schluss && !leer) { ml_txt_zeichen(out, &o, cap, ' '); leer = 1; }
            continue;
        }
        uint32_t cp = (uint8_t)c;
        if (c == '&') {
            size_t e = i + 1; while (e < n && e < i + 10 && in[e] != ';' && in[e] != ' ' && in[e] != '&' && in[e] != '<') e++;
            if (e < n && in[e] == ';' && ml_entity(in + i + 1, (int)(e - i - 1), &cp)) { i = e + 1; goto zeichen; }
            cp = '&';
        }
        i++;
zeichen:
        if (cp == ' ' || cp == '\t' || cp == '\r' || cp == '\n' || cp == 160) {
            if (!leer && !zeilenanfang) { ml_txt_zeichen(out, &o, cap, ' '); }
            leer = 1; continue;
        }
        {   char tmp[8]; size_t tl = 0;
            if (cp < 256) { tmp[0] = (char)cp; tl = 1; if (cp >= 0x80 && cp < 0xA0) tl = 0; }
            else ml_cp_ausgeben(cp, tmp, &tl, sizeof tmp);
            for (size_t k = 0; k < tl && k < 7; k++) ml_txt_zeichen(out, &o, cap, tmp[k]);
            if (tl) { leer = 0; zeilenanfang = 0; nl_count = 0; }
        }
    }
    while (o > 0 && o <= cap && (out[o - 1] == ' ' || out[o - 1] == '\n')) o--;
    if (cap) out[o < cap ? o : cap - 1] = 0;
    return o < cap ? o : (cap ? cap - 1 : 0);
}

#define ML_ANH_MAX 24
#define ML_KOD_7BIT 0
#define ML_KOD_B64  1
#define ML_KOD_QP   2

typedef struct {
    char name[104]; char typ[56];
    const uint8_t* rumpf; size_t rumpf_n;       /* kodierter Rumpf im Rohtext */
    int kod; int inline_bild;
} ml_anhang;

typedef struct {
    char von[160], an[256], cc[200], betreff[200], datum[48], msgid[200], antwort_an[160], references[300];
    char* text; size_t text_n, text_cap;
    int ist_html;           /* Text stammt aus HTML */
    int hat_text;
    int gekuerzt;           /* Nachricht war nicht vollstaendig */
    ml_anhang anh[ML_ANH_MAX]; int n_anh;
} ml_nachricht;

static void ml_text_anhaengen(ml_nachricht* m, const char* s, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (m->text_n + 1 >= m->text_cap) { m->gekuerzt = m->gekuerzt | 2; break; }
        m->text[m->text_n++] = s[i];
    }
    if (m->text_cap) m->text[m->text_n] = 0;
}

static int ml_kodierung_von(const char* cte) {
    if (ml_gleich_ci(cte, "base64")) return ML_KOD_B64;
    if (ml_gleich_ci(cte, "quoted-printable")) return ML_KOD_QP;
    return ML_KOD_7BIT;
}

/* Rumpf eines Teils dekodieren. Rueckgabe: Bytes (<= cap) */
static size_t ml_rumpf_dek(const uint8_t* p, size_t n, int kod, uint8_t* out, size_t cap) {
    if (kod == ML_KOD_B64) return ml_b64_dek(p, n, out, cap);
    if (kod == ML_KOD_QP) return ml_qp_dek(p, n, out, cap, 0);
    size_t k = n < cap ? n : cap;
    for (size_t i = 0; i < k; i++) out[i] = p[i];
    return k;
}

static void ml_dateiname_aufraeumen(char* s) {
    for (int i = 0; s[i]; i++) { char c = s[i]; if (c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|' || (uint8_t)c < 32) s[i] = '_'; }
}

static void ml_teil_lesen(const uint8_t* p, size_t n, int tiefe, ml_nachricht* m, uint8_t* scratch, size_t scratch_n);

/* Bei multipart: Grenzen suchen und jeden Teil an f melden */
static void ml_multipart(const uint8_t* p, size_t n, const char* grenze, int alternative, int tiefe, ml_nachricht* m, uint8_t* scratch, size_t scratch_n) {
    int gl = ml_len(grenze);
    if (gl == 0 || gl > 200) return;
    /* Teile: Zeilen "--grenze" (Trenner) und "--grenze--" (Ende) */
    size_t starts[64], ends[64]; int np = 0;
    size_t i = 0; int offen = 0; size_t teil_start = 0;
    while (i < n) {
        size_t z = i, e = i; while (e < n && p[e] != '\n') e++;
        size_t le = e; if (le > z && p[le - 1] == '\r') le--;
        size_t nx = e < n ? e + 1 : n;
        if (le - z >= (size_t)gl + 2 && p[z] == '-' && p[z + 1] == '-') {
            int ok = 1; for (int k = 0; k < gl; k++) if (p[z + 2 + (size_t)k] != (uint8_t)grenze[k]) { ok = 0; break; }
            if (ok) {
                int ende = (le - z >= (size_t)gl + 4 && p[z + 2 + (size_t)gl] == '-' && p[z + 3 + (size_t)gl] == '-');
                if (offen && np < 64) { starts[np] = teil_start; size_t te = z; if (te > teil_start && p[te - 1] == '\n') te--; if (te > teil_start && p[te - 1] == '\r') te--; ends[np] = te; np++; }
                offen = !ende; teil_start = nx;
                if (ende) break;
            }
        }
        i = nx;
    }
    if (offen && np < 64) { starts[np] = teil_start; ends[np] = n; np++; m->gekuerzt |= 1; }
    if (alternative) {
        /* bester Teil: text/plain vor text/html vor Rest; spaetere Teile sind in der Regel "reicher" */
        int beste = -1, bestw = -1;
        for (int k = 0; k < np; k++) {
            size_t rb; size_t he = ml_kopf_ende(p + starts[k], ends[k] - starts[k], &rb);
            char ct[160]; if (!ml_hdr_hole(p + starts[k], he, "Content-Type", ct, sizeof ct)) ml_kopie(ct, "text/plain", sizeof ct);
            int w = ml_beginnt_ci(ct, "text/plain") ? 3 : ml_beginnt_ci(ct, "multipart/") ? 2 : ml_beginnt_ci(ct, "text/html") ? 1 : 0;
            if (w > bestw || (w == bestw && w == 2)) { bestw = w; beste = k; }
        }
        if (beste >= 0 && bestw > 0) { ml_teil_lesen(p + starts[beste], ends[beste] - starts[beste], tiefe + 1, m, scratch, scratch_n); return; }
    }
    for (int k = 0; k < np; k++) ml_teil_lesen(p + starts[k], ends[k] - starts[k], tiefe + 1, m, scratch, scratch_n);
}

static void ml_teil_lesen(const uint8_t* p, size_t n, int tiefe, ml_nachricht* m, uint8_t* scratch, size_t scratch_n) {
    if (tiefe > 8) return;
    size_t rumpf; size_t he = ml_kopf_ende(p, n, &rumpf);
    char ct[300], cte[40], cd[300];
    if (!ml_hdr_hole(p, he, "Content-Type", ct, sizeof ct)) ml_kopie(ct, "text/plain; charset=us-ascii", sizeof ct);
    if (!ml_hdr_hole(p, he, "Content-Transfer-Encoding", cte, sizeof cte)) cte[0] = 0;
    if (!ml_hdr_hole(p, he, "Content-Disposition", cd, sizeof cd)) cd[0] = 0;
    const uint8_t* rp = p + rumpf; size_t rn = n - rumpf;
    if (ml_beginnt_ci(ct, "multipart/")) {
        char gr[220];
        if (ml_param_hole(ct, "boundary", gr, sizeof gr)) ml_multipart(rp, rn, gr, ml_beginnt_ci(ct, "multipart/alternative"), tiefe, m, scratch, scratch_n);
        return;
    }
    int ist_anhang = ml_beginnt_ci(cd, "attachment");
    int ist_text = ml_beginnt_ci(ct, "text/plain") || ml_beginnt_ci(ct, "text/html");
    char name[104]; name[0] = 0;
    ml_param_hole(cd, "filename", name, sizeof name);
    if (!name[0]) ml_param_hole(ct, "name", name, sizeof name);
    if (name[0]) { char t2[104]; ml_hdr_dek(name, t2, sizeof t2); ml_kopie(name, t2, sizeof name); }
    if (ist_text && !ist_anhang && !(name[0] && ml_beginnt_ci(cd, "inline") == 0 && ml_len(cd) > 0 && 0)) {
        int kod = ml_kodierung_von(cte);
        size_t dn = ml_rumpf_dek(rp, rn, kod, scratch, scratch_n);
        char cs[40]; if (!ml_param_hole(ct, "charset", cs, sizeof cs)) cs[0] = 0;
        int html = ml_beginnt_ci(ct, "text/html");
        /* Zeichensatz -> Latin-1 an den Anfang des Platzes hinter den Rohdaten legen: wir nutzen m->text direkt */
        if (!html) {
            static char tmp[1];
            (void)tmp;
            /* direkt anhaengen, mit Zeilenenden \n */
            size_t alt = m->text_n;
            if (m->hat_text && m->text_n > 0) ml_text_anhaengen(m, "\n\n", 2);
            size_t frei = m->text_cap > m->text_n ? m->text_cap - m->text_n : 0;
            if (frei > 1) {
                size_t l = ml_zeichensatz_latin1(cs, scratch, dn, m->text + m->text_n, frei);
                /* CR entfernen */
                size_t w = 0; for (size_t k = 0; k < l; k++) { char c = m->text[m->text_n + k]; if (c != '\r') m->text[m->text_n + w++] = c; }
                m->text_n += w; m->text[m->text_n] = 0;
                if (dn >= scratch_n) m->gekuerzt |= 2;
            }
            (void)alt;
            m->hat_text = 1;
        } else {
            /* HTML: erst nach Latin-1 wandeln (an das Ende des Scratch-Bereichs), dann in Text */
            size_t cap2 = scratch_n > dn ? scratch_n - dn : 0;
            if (cap2 > 1) {
                char* l1 = (char*)scratch + dn;
                size_t l = ml_zeichensatz_latin1(cs, scratch, dn, l1, cap2);
                if (m->hat_text && m->text_n > 0) ml_text_anhaengen(m, "\n\n", 2);
                size_t frei = m->text_cap > m->text_n ? m->text_cap - m->text_n : 0;
                if (frei > 1) { size_t t = ml_html_text(l1, l, m->text + m->text_n, frei); m->text_n += t; m->text[m->text_n] = 0; }
                m->ist_html = 1; m->hat_text = 1;
            }
        }
        return;
    }
    /* Anhang */
    if (m->n_anh < ML_ANH_MAX) {
        ml_anhang* a = &m->anh[m->n_anh++];
        char typ[56]; int tl = 0; while (ct[tl] && ct[tl] != ';' && tl < 55) { typ[tl] = ct[tl]; tl++; } typ[tl] = 0;
        while (tl > 0 && typ[tl - 1] == ' ') typ[--tl] = 0;
        ml_kopie(a->typ, typ, sizeof a->typ);
        if (!name[0]) {
            if (ml_beginnt_ci(typ, "message/rfc822")) ml_kopie(name, "Nachricht.eml", sizeof name);
            else { ml_kopie(name, "Anhang", sizeof name); ml_anh_zahl(name, (uint64_t)m->n_anh, sizeof name); }
        }
        ml_dateiname_aufraeumen(name);
        ml_kopie(a->name, name, sizeof a->name);
        a->rumpf = rp; a->rumpf_n = rn; a->kod = ml_kodierung_von(cte);
        a->inline_bild = ml_beginnt_ci(cd, "inline") && ml_beginnt_ci(typ, "image/");
    }
}

/* Gesamte Nachricht lesen. text/text_cap: Puffer fuer den Text; scratch: Arbeitspuffer (mind. 2 * Rumpfgroesse sinnvoll). */
static void ml_nachricht_lesen(const uint8_t* raw, size_t len, ml_nachricht* m, char* text, size_t text_cap, uint8_t* scratch, size_t scratch_n) {
    memset(m, 0, sizeof *m);
    m->text = text; m->text_cap = text_cap; if (text_cap) text[0] = 0;
    size_t rumpf; size_t he = ml_kopf_ende(raw, len, &rumpf);
    char t[900];
    if (ml_hdr_hole(raw, he, "From", t, sizeof t)) ml_hdr_dek(t, m->von, sizeof m->von);
    if (ml_hdr_hole(raw, he, "To", t, sizeof t)) ml_hdr_dek(t, m->an, sizeof m->an);
    if (ml_hdr_hole(raw, he, "Cc", t, sizeof t)) ml_hdr_dek(t, m->cc, sizeof m->cc);
    if (ml_hdr_hole(raw, he, "Subject", t, sizeof t)) ml_hdr_dek(t, m->betreff, sizeof m->betreff);
    if (ml_hdr_hole(raw, he, "Date", t, sizeof t)) ml_kopie(m->datum, t, sizeof m->datum);
    if (ml_hdr_hole(raw, he, "Message-ID", t, sizeof t)) ml_kopie(m->msgid, t, sizeof m->msgid);
    if (ml_hdr_hole(raw, he, "Reply-To", t, sizeof t)) ml_hdr_dek(t, m->antwort_an, sizeof m->antwort_an);
    if (ml_hdr_hole(raw, he, "References", t, sizeof t)) ml_kopie(m->references, t, sizeof m->references);
    ml_teil_lesen(raw, len, 0, m, scratch, scratch_n);
}

/* Anhang dekodieren; Rueckgabe: Bytes */
static size_t ml_anhang_dek(const ml_anhang* a, uint8_t* out, size_t cap) { return ml_rumpf_dek(a->rumpf, a->rumpf_n, a->kod, out, cap); }

/* "Name <adr@x>" -> Anzeigename (sonst Adresse) in out; adr (optional) = reine Adresse */
static void ml_adresse_zerlegen(const char* in, char* name, int nmax, char* adr, int amax) {
    int lt = -1, gt = -1;
    for (int i = 0; in[i]; i++) { if (in[i] == '<' && lt < 0) lt = i; if (in[i] == '>' && lt >= 0 && gt < 0) gt = i; }
    if (adr) {
        int o = 0;
        if (lt >= 0 && gt > lt) { for (int i = lt + 1; i < gt && o < amax - 1; i++) adr[o++] = in[i]; }
        else { int i = 0; while (in[i] == ' ') i++; for (; in[i] && in[i] != ' ' && in[i] != ',' && o < amax - 1; i++) adr[o++] = in[i]; }
        adr[o] = 0;
    }
    if (name) {
        int o = 0;
        if (lt > 0) {
            int a = 0, e = lt; while (a < e && (in[a] == ' ' || in[a] == '"')) a++; while (e > a && (in[e - 1] == ' ' || in[e - 1] == '"')) e--;
            for (int i = a; i < e && o < nmax - 1; i++) name[o++] = in[i];
        }
        if (o == 0) { const char* s = in; int i = 0; if (lt >= 0 && gt > lt) { s = in + lt + 1; for (; s[i] && s[i] != '>' && o < nmax - 1; i++) name[o++] = s[i]; } else for (; in[i] && o < nmax - 1; i++) name[o++] = in[i]; }
        name[o] = 0;
    }
}

/* Datum "Tue, 3 Feb 2026 10:11:12 +0100" -> "03.02.2026 10:11" (Uhrzeit des Absenders, keine Umrechnung) */
static void ml_datum_kurz(const char* d, char* out, int max) {
    static const char* M[12] = { "jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec" };
    const char* p = d; int tag = 0, mon = 0, jahr = 0, h = 0, mi = 0;
    while (*p == ' ') p++;
    { const char* q = p; while (*q && *q != ',' && *q != ' ') q++; if (*q == ',') p = q + 1; }
    while (*p == ' ') p++;
    if (*p < '0' || *p > '9') { ml_kopie(out, d, max); return; }
    while (*p >= '0' && *p <= '9') tag = tag * 10 + (*p++ - '0');
    while (*p == ' ' || *p == '-') p++;
    for (int i = 0; i < 12; i++) if (ml_beginnt_ci(p, M[i])) { mon = i + 1; break; }
    while (*p && *p != ' ' && *p != '-') p++;
    while (*p == ' ' || *p == '-') p++;
    while (*p >= '0' && *p <= '9') jahr = jahr * 10 + (*p++ - '0');
    if (jahr < 100) jahr += jahr < 70 ? 2000 : 1900;
    while (*p == ' ') p++;
    while (*p >= '0' && *p <= '9') h = h * 10 + (*p++ - '0');
    if (*p == ':') p++;
    while (*p >= '0' && *p <= '9') mi = mi * 10 + (*p++ - '0');
    if (!mon || !tag) { ml_kopie(out, d, max); return; }
    char t[24]; int o = 0;
    t[o++] = (char)('0' + tag / 10); t[o++] = (char)('0' + tag % 10); t[o++] = '.';
    t[o++] = (char)('0' + mon / 10); t[o++] = (char)('0' + mon % 10); t[o++] = '.';
    t[o++] = (char)('0' + jahr / 1000 % 10); t[o++] = (char)('0' + jahr / 100 % 10); t[o++] = (char)('0' + jahr / 10 % 10); t[o++] = (char)('0' + jahr % 10); t[o++] = ' ';
    t[o++] = (char)('0' + h / 10 % 10); t[o++] = (char)('0' + h % 10); t[o++] = ':'; t[o++] = (char)('0' + mi / 10 % 10); t[o++] = (char)('0' + mi % 10); t[o] = 0;
    ml_kopie(out, t, max);
}

/* ═══════════════════════ Teil 3: Transport + IMAP ═══════════════════════ */

#define ML_RB 16384
typedef struct ml_tr {
    int  (*senden)(void* c, const void* b, int n);    /* gesendete Bytes (>0), 0 = gerade nicht, <0 Fehler */
    int  (*lesen)(void* c, void* b, int max);         /* Bytes, 0 = noch nichts, <0 = Ende/Fehler */
    int  (*warten)(void* c);                          /* kurz warten + Ereignisse bedienen; <>0 = Abbruch gewuenscht */
    uint32_t (*jetzt)(void* c);                       /* Millisekunden */
    void* c;
    uint8_t rb[ML_RB]; int rp, rn;
    int tot, abbruch;
    uint32_t timeout_ms;
    char fehler[200];
    /* STARTTLS: starttls = 1 -> nach der Begruessung wird auf TLS umgestellt; hochstufen() macht den TLS-Handshake auf der bestehenden Verbindung (0 = ok) */
    int starttls; int (*hochstufen)(void* c);
} ml_tr;

static void ml_tr_init(ml_tr* t) { t->rp = t->rn = 0; t->tot = 0; t->abbruch = 0; t->fehler[0] = 0; if (!t->timeout_ms) t->timeout_ms = 30000; }
static void ml_tr_fehler(ml_tr* t, const char* s) { if (!t->fehler[0]) ml_kopie(t->fehler, s, sizeof t->fehler); }

static int ml_tr_fuellen(ml_tr* t) {
    uint32_t start = t->jetzt ? t->jetzt(t->c) : 0;
    for (;;) {
        if (t->tot) return 0;
        int n = t->lesen(t->c, t->rb, ML_RB);
        if (n > 0) { t->rp = 0; t->rn = n; return 1; }
        if (n < 0) { t->tot = 1; ml_tr_fehler(t, "Die Verbindung wurde vom Server beendet."); return 0; }
        if (t->warten && t->warten(t->c)) { t->abbruch = 1; t->tot = 1; ml_tr_fehler(t, "Abgebrochen."); return 0; }
        if (t->jetzt && t->jetzt(t->c) - start > t->timeout_ms) { t->tot = 1; ml_tr_fehler(t, "Zeitueberschreitung: der Server antwortet nicht."); return 0; }
    }
}
static int ml_tr_byte(ml_tr* t) { if (t->rp >= t->rn && !ml_tr_fuellen(t)) return -1; return t->rb[t->rp++]; }
/* Zeile ohne CRLF; zu lange Zeilen werden gekuerzt (der Rest verworfen). Rueckgabe Laenge oder -1 */
static int ml_tr_zeile(ml_tr* t, char* buf, int max) {
    int o = 0;
    for (;;) {
        int c = ml_tr_byte(t);
        if (c < 0) return -1;
        if (c == '\n') { if (o > 0 && buf[o - 1] == '\r') o--; buf[o < max ? o : max - 1] = 0; return o < max ? o : max - 1; }
        if (o < max - 1) buf[o++] = (char)c;
        else if (o == max - 1) { o++; }   /* markiert "gekuerzt", ohne den Puffer zu ueberlaufen */
        if (o > max) o = max;
    }
}
static int ml_tr_senden(ml_tr* t, const void* d, size_t n) {
    const uint8_t* p = (const uint8_t*)d; size_t ok = 0;
    uint32_t start = t->jetzt ? t->jetzt(t->c) : 0;
    while (ok < n) {
        size_t k = n - ok; if (k > 8192) k = 8192;
        int r = t->senden(t->c, p + ok, (int)k);
        if (r < 0) { t->tot = 1; ml_tr_fehler(t, "Senden fehlgeschlagen (Verbindung beendet)."); return -1; }
        if (r == 0) {
            if (t->warten && t->warten(t->c)) { t->abbruch = 1; t->tot = 1; ml_tr_fehler(t, "Abgebrochen."); return -1; }
            if (t->jetzt && t->jetzt(t->c) - start > t->timeout_ms) { t->tot = 1; ml_tr_fehler(t, "Zeitueberschreitung beim Senden."); return -1; }
            continue;
        }
        ok += (size_t)r; start = t->jetzt ? t->jetzt(t->c) : 0;
    }
    return 0;
}
static int ml_tr_text(ml_tr* t, const char* s) { return ml_tr_senden(t, s, (size_t)ml_len(s)); }

/* n Bytes lesen, die ersten cap in dst ablegen (Rest verwerfen). Rueckgabe: 0 ok, -1 Fehler */
static int ml_tr_lesen_n(ml_tr* t, uint8_t* dst, size_t n, size_t cap) {
    size_t o = 0;
    while (o < n) {
        if (t->rp >= t->rn && !ml_tr_fuellen(t)) return -1;
        size_t k = (size_t)(t->rn - t->rp); if (k > n - o) k = n - o;
        if (dst && o < cap) { size_t c = k; if (o + c > cap) c = cap - o; memcpy(dst + o, t->rb + t->rp, c); }
        t->rp += (int)k; o += k;
    }
    return 0;
}

/* ── IMAP ── */
#define ML_F_SEEN 1
#define ML_F_ANSWERED 2
#define ML_F_FLAGGED 4
#define ML_F_DELETED 8
#define ML_F_DRAFT 16

#define ML_A_NOSELECT 1
#define ML_A_TRASH 2
#define ML_A_SENT 4
#define ML_A_DRAFTS 8
#define ML_A_JUNK 16
#define ML_A_ALL 32
#define ML_A_ARCHIVE 64
#define ML_A_INBOX 128

typedef struct { char name[128]; char anzeige[96]; char trenner; uint16_t attr; } ml_ordner;
typedef struct { uint32_t uid, seq, groesse; uint8_t flags; char von[72]; char betreff[104]; char datum[20]; } ml_kopf;

typedef struct {
    ml_tr* t;
    int tagn;
    char caps[600];
    uint32_t exists, uidvalidity, uidnext;
    uint8_t* ab; size_t ab_cap, ab_n; int ab_gekuerzt;     /* Antwortpuffer (Rohdaten des Servers) */
    char fehler[220];                                      /* Satz des Servers bei NO/BAD bzw. Transportfehler */
    int hat_uidplus;
} ml_imap;

static void ml_ab_add(ml_imap* S, const void* d, size_t n) {
    size_t frei = S->ab_cap - S->ab_n; size_t k = n < frei ? n : frei;
    if (k) memcpy(S->ab + S->ab_n, d, k);
    S->ab_n += k; if (k < n) S->ab_gekuerzt = 1;
}
static void ml_imap_fehlertext(ml_imap* S, const char* zeile_ab_status) {
    const char* p = zeile_ab_status;
    while (*p == ' ') p++;
    ml_kopie(S->fehler, p, sizeof S->fehler);
}
static int ml_ist_zahl(const char* s) { if (!*s) return 0; for (; *s; s++) if (*s < '0' || *s > '9') return 0; return 1; }

/* Zeile endet auf {n} oder {n+}: n liefern, sonst -1 */
static long ml_literal_am_ende(const char* z, int len) {
    if (len < 3 || z[len - 1] != '}') return -1;
    int i = len - 2; if (z[i] == '+') i--;
    int e = i; long v = 0, mul = 1;
    while (i >= 0 && z[i] >= '0' && z[i] <= '9') { v += (z[i] - '0') * mul; mul *= 10; i--; if (mul > 1000000000L) return -1; }
    if (i < 0 || z[i] != '{' || i == e) return -1;
    return v;
}

/* Befehl senden und die Antwort bis zur getaggten Zeile lesen. Rueckgabe: 1 = OK, 0 = NO/BAD (fehler gesetzt), -1 = Transportfehler */
static int ml_imap_cmd(ml_imap* S, const char* cmd) {
    char tag[12]; tag[0] = 'A'; int tn = ++S->tagn; tag[1] = (char)('0' + tn / 1000 % 10); tag[2] = (char)('0' + tn / 100 % 10); tag[3] = (char)('0' + tn / 10 % 10); tag[4] = (char)('0' + tn % 10); tag[5] = 0;
    S->ab_n = 0; S->ab_gekuerzt = 0; S->fehler[0] = 0;
    ml_tr* t = S->t;
    if (ml_tr_text(t, tag) || ml_tr_text(t, " ") || ml_tr_text(t, cmd) || ml_tr_text(t, "\r\n")) { ml_kopie(S->fehler, t->fehler, sizeof S->fehler); return -1; }
    static char z[8192];
    for (;;) {
        int l = ml_tr_zeile(t, z, sizeof z);
        if (l < 0) { ml_kopie(S->fehler, t->fehler, sizeof S->fehler); return -1; }
        if (l >= 5 && z[0] == 'A' && z[1] == tag[1] && z[2] == tag[2] && z[3] == tag[3] && z[4] == tag[4] && z[5] == ' ') {
            if (z[6] == 'O' && z[7] == 'K') { ml_imap_fehlertext(S, z + 8); return 1; }
            ml_imap_fehlertext(S, z + 6); return 0;
        }
        ml_ab_add(S, z, (size_t)l); ml_ab_add(S, "\r\n", 2);
        for (;;) {
            long lit = ml_literal_am_ende(z, l);
            if (lit < 0) break;
            size_t frei = S->ab_cap - S->ab_n; size_t k = (size_t)lit < frei ? (size_t)lit : frei;
            if (ml_tr_lesen_n(t, S->ab + S->ab_n, (size_t)lit, k)) { ml_kopie(S->fehler, t->fehler, sizeof S->fehler); return -1; }
            S->ab_n += k; if ((size_t)lit > k) S->ab_gekuerzt = 1;
            l = ml_tr_zeile(t, z, sizeof z);                 /* Rest der logischen Zeile */
            if (l < 0) { ml_kopie(S->fehler, t->fehler, sizeof S->fehler); return -1; }
            ml_ab_add(S, z, (size_t)l); ml_ab_add(S, "\r\n", 2);
        }
    }
}

/* Antwortpuffer durchgehen: logische Zeilen (Literale eingeschlossen). *pos fortschreiben; Rueckgabe 0 = Ende */
static int ml_ab_zeile(const uint8_t* p, size_t n, size_t* pos, size_t* a, size_t* e) {
    if (*pos >= n) return 0;
    size_t i = *pos; *a = i;
    for (;;) {
        size_t z = i; while (i < n && p[i] != '\n') i++;
        size_t le = i; if (le > z && p[le - 1] == '\r') le--;
        i = i < n ? i + 1 : n;
        long lit = ml_literal_am_ende((const char*)p + z, (int)(le - z));
        if (lit >= 0 && i < n) { i += (size_t)lit; if (i > n) i = n; if (i >= n) { *e = n; *pos = n; return 1; } continue; }
        *e = le; *pos = i; return 1;
    }
}

/* Atom/Zahl/Quoted aus Zeile lesen (fuer LIST/FETCH-Parser). p zeigt auf den Anfang, wird weitergeschoben. */
static void ml_ueberspring(const uint8_t* p, size_t e, size_t* i) { while (*i < e && (p[*i] == ' ')) (*i)++; }
static uint32_t ml_zahl(const uint8_t* p, size_t e, size_t* i) { uint32_t v = 0; while (*i < e && p[*i] >= '0' && p[*i] <= '9') { v = v * 10 + (p[*i] - '0'); (*i)++; } return v; }

static int ml_imap_cmd(ml_imap* S, const char* cmd);
/* Nach "STARTTLS"/OK: Puffer darf nichts Unverschluesseltes mehr enthalten (Einschleusen), dann Handshake. 1 = ok */
static int ml_tr_hochstufen(ml_tr* t, char* fehler, size_t fmax) {
    if (t->rp < t->rn) { ml_kopie(fehler, "Unverschluesselte Daten nach STARTTLS erhalten; Verbindung abgebrochen.", (int)fmax); return 0; }
    t->rp = t->rn = 0;
    if (!t->hochstufen || t->hochstufen(t->c) != 0) { ml_kopie(fehler, t->fehler[0] ? t->fehler : "Die Umstellung auf TLS ist fehlgeschlagen.", (int)fmax); return 0; }
    return 1;
}
static int ml_imap_start(ml_imap* S, ml_tr* t, uint8_t* ab, size_t ab_cap) {
    memset(S, 0, sizeof *S);
    S->t = t; S->ab = ab; S->ab_cap = ab_cap;
    ml_tr_init(t);
    static char z[2048];
    int l = ml_tr_zeile(t, z, sizeof z);
    if (l < 0) { ml_kopie(S->fehler, t->fehler, sizeof S->fehler); return 0; }
    if (!(l >= 4 && z[0] == '*' && z[2] == 'O' && z[3] == 'K') && !(l >= 9 && z[2] == 'P')) { ml_kopie(S->fehler, "Unerwartete Begruessung des Servers.", sizeof S->fehler); if (l > 5) ml_kopie(S->fehler, z, sizeof S->fehler); return 0; }
    if (t->starttls) {
        int r = ml_imap_cmd(S, "STARTTLS");
        if (r < 0) return 0;
        if (r == 0) { if (!S->fehler[0]) ml_kopie(S->fehler, "Der Server hat STARTTLS abgelehnt.", sizeof S->fehler); return 0; }
        if (!ml_tr_hochstufen(t, S->fehler, sizeof S->fehler)) return 0;
    }
    return 1;
}

static void ml_b64_text(const char* user, const char* pass, char* out, size_t cap) {   /* base64("\0user\0pass") in UTF-8 */
    static uint8_t t[600]; size_t o = 0;
    t[o++] = 0;
    o += ml_latin1_utf8((const uint8_t*)user, (size_t)ml_len(user), t + o, 250);
    t[o++] = 0;
    o += ml_latin1_utf8((const uint8_t*)pass, (size_t)ml_len(pass), t + o, 250);
    ml_b64_kod(t, o, out, cap, 0);
}
static void ml_quote(char* out, int max, const char* s) {
    int o = 0; out[o++] = '"';
    for (int i = 0; s[i] && o < max - 3; i++) { if (s[i] == '"' || s[i] == '\\') out[o++] = '\\'; out[o++] = s[i]; }
    out[o++] = '"'; out[o] = 0;
}

/* XOAUTH2: Ist das "Kennwort" ein Zugriffstoken (erstes Zeichen \x01), wird statt PLAIN/LOGIN XOAUTH2 verwendet. */
static int ml_ist_token(const char* pass) { return pass && pass[0] == '\x01'; }
static void ml_xoauth2_text(const char* user, const char* token, char* out, size_t cap) {
    static uint8_t raw[1400]; size_t n = 0;
    const char* a = "user="; while (*a && n < sizeof raw - 2) raw[n++] = (uint8_t)*a++;
    while (*user && n < sizeof raw - 2) raw[n++] = (uint8_t)*user++;
    if (n < sizeof raw - 2) raw[n++] = 1;
    a = "auth=Bearer "; while (*a && n < sizeof raw - 2) raw[n++] = (uint8_t)*a++;
    while (*token && n < sizeof raw - 3) raw[n++] = (uint8_t)*token++;
    raw[n++] = 1; raw[n++] = 1;
    ml_b64_kod(raw, n, out, cap, 0);
}

/* Anmelden. Rueckgabe: 1 ok, 0 abgelehnt (fehler = Satz des Servers), -1 Transportfehler */
static int ml_imap_anmelden(ml_imap* S, const char* user, const char* pass) {
    int r = ml_imap_cmd(S, "CAPABILITY");
    if (r < 0) return -1;
    S->caps[0] = 0;
    { size_t pos = 0, a, e; while (ml_ab_zeile(S->ab, S->ab_n, &pos, &a, &e)) {
        if (e - a > 13 && S->ab[a] == '*' && S->ab[a + 2] == 'C' && S->ab[a + 3] == 'A') { size_t k = e - a - 13; if (k > sizeof S->caps - 1) k = sizeof S->caps - 1; memcpy(S->caps, S->ab + a + 13, k); S->caps[k] = 0; }
    } }
    S->hat_uidplus = ml_suche_ci(S->caps, "UIDPLUS") != 0;
    int oa = ml_ist_token(pass);
    int plain = oa || ml_suche_ci(S->caps, "AUTH=PLAIN") != 0;
    if (plain) {
        ml_tr* t = S->t; static char z[1024];
        char tag[8]; int tn = ++S->tagn; tag[0] = 'A'; tag[1] = (char)('0' + tn / 1000 % 10); tag[2] = (char)('0' + tn / 100 % 10); tag[3] = (char)('0' + tn / 10 % 10); tag[4] = (char)('0' + tn % 10); tag[5] = 0;
        if (ml_tr_text(t, tag) || ml_tr_text(t, oa ? " AUTHENTICATE XOAUTH2\r\n" : " AUTHENTICATE PLAIN\r\n")) { ml_kopie(S->fehler, t->fehler, sizeof S->fehler); return -1; }
        int l = ml_tr_zeile(t, z, sizeof z);
        if (l < 0) { ml_kopie(S->fehler, t->fehler, sizeof S->fehler); return -1; }
        if (z[0] == '+') {
            static char b[2000]; if (oa) ml_xoauth2_text(user, pass + 1, b, sizeof b); else ml_b64_text(user, pass, b, sizeof b);
            if (ml_tr_text(t, b) || ml_tr_text(t, "\r\n")) { ml_kopie(S->fehler, t->fehler, sizeof S->fehler); return -1; }
            for (;;) {
                l = ml_tr_zeile(t, z, sizeof z);
                if (l < 0) { ml_kopie(S->fehler, t->fehler, sizeof S->fehler); return -1; }
                if (z[0] == '+') { ml_tr_text(t, "\r\n"); continue; }   /* Server wartet auf mehr (Fehler-Challenge): leer beantworten */
                if (z[0] == 'A' && z[5] == ' ') { if (z[6] == 'O' && z[7] == 'K') return 1; ml_imap_fehlertext(S, z + 6); return 0; }
            }
        }
        /* getaggte Absage direkt */
        if (z[0] == 'A' && z[5] == ' ') { if (z[6] == 'O' && z[7] == 'K') return 1; ml_imap_fehlertext(S, z + 6); }
        else { ml_kopie(S->fehler, z, sizeof S->fehler); }
        if (oa) return 0;
        /* weiter mit LOGIN */
    }
    if (ml_suche_ci(S->caps, "LOGINDISABLED")) { if (!S->fehler[0]) ml_kopie(S->fehler, "Der Server erlaubt keine Anmeldung mit Kennwort (LOGINDISABLED).", sizeof S->fehler); return 0; }
    static char cmd[700], q1[300], q2[300];
    uint8_t u8[260], p8[260]; size_t ul = ml_latin1_utf8((const uint8_t*)user, (size_t)ml_len(user), u8, 250), pl = ml_latin1_utf8((const uint8_t*)pass, (size_t)ml_len(pass), p8, 250);
    u8[ul] = 0; p8[pl] = 0;
    ml_quote(q1, sizeof q1, (const char*)u8); ml_quote(q2, sizeof q2, (const char*)p8);
    ml_kopie(cmd, "LOGIN ", sizeof cmd); ml_anh(cmd, q1, sizeof cmd); ml_anh(cmd, " ", sizeof cmd); ml_anh(cmd, q2, sizeof cmd);
    r = ml_imap_cmd(S, cmd);
    return r;
}

static int ml_attr_aus_text(const char* a) {
    int r = 0;
    if (ml_gleich_ci(a, "\\Noselect") || ml_gleich_ci(a, "\\NonExistent")) r |= ML_A_NOSELECT;
    else if (ml_gleich_ci(a, "\\Trash")) r |= ML_A_TRASH;
    else if (ml_gleich_ci(a, "\\Sent")) r |= ML_A_SENT;
    else if (ml_gleich_ci(a, "\\Drafts")) r |= ML_A_DRAFTS;
    else if (ml_gleich_ci(a, "\\Junk")) r |= ML_A_JUNK;
    else if (ml_gleich_ci(a, "\\All")) r |= ML_A_ALL;
    else if (ml_gleich_ci(a, "\\Archive")) r |= ML_A_ARCHIVE;
    return r;
}

/* Ordnerliste. Rueckgabe: Anzahl, <0 Fehler */
static int ml_imap_ordner(ml_imap* S, ml_ordner* o, int max) {
    int r = ml_imap_cmd(S, "LIST \"\" \"*\"");
    if (r <= 0) return r < 0 ? -1 : -2;
    int n = 0; size_t pos = 0, a, e;
    while (ml_ab_zeile(S->ab, S->ab_n, &pos, &a, &e) && n < max) {
        const uint8_t* p = S->ab;
        if (!(e - a > 7 && p[a] == '*' && p[a + 2] == 'L' && p[a + 3] == 'I' && p[a + 4] == 'S' && p[a + 5] == 'T')) continue;
        size_t i = a + 6; ml_ueberspring(p, e, &i);
        memset(&o[n], 0, sizeof o[n]);
        if (i < e && p[i] == '(') {
            i++;
            while (i < e && p[i] != ')') {
                char at[40]; int al = 0; while (i < e && p[i] != ' ' && p[i] != ')') { if (al < 39) at[al++] = (char)p[i]; i++; }
                at[al] = 0; o[n].attr |= (uint16_t)ml_attr_aus_text(at);
                ml_ueberspring(p, e, &i);
            }
            if (i < e) i++;
        }
        ml_ueberspring(p, e, &i);
        if (i < e && p[i] == '"') { i++; if (i < e) { o[n].trenner = (char)(p[i] == '\\' && i + 1 < e ? p[i + 1] : p[i]); } while (i < e && p[i] != '"') { if (p[i] == '\\') i++; i++; } if (i < e) i++; }
        else { while (i < e && p[i] != ' ') i++; }      /* NIL */
        ml_ueberspring(p, e, &i);
        int nl = 0;
        if (i < e && p[i] == '"') { i++; while (i < e && p[i] != '"' && nl < 127) { if (p[i] == '\\' && i + 1 < e) i++; o[n].name[nl++] = (char)p[i]; i++; } }
        else if (i < e && p[i] == '{') { long lit = ml_literal_am_ende((const char*)p + i, (int)(e - i)); (void)lit; while (i < e && p[i] != '\n') i++; i++; while (i < e && nl < 127 && p[i] != '\r') o[n].name[nl++] = (char)p[i++]; }
        else { while (i < e && p[i] != ' ' && nl < 127) o[n].name[nl++] = (char)p[i++]; }
        o[n].name[nl] = 0;
        if (!o[n].name[0]) continue;
        if (ml_gleich_ci(o[n].name, "INBOX")) o[n].attr |= ML_A_INBOX;
        ml_mutf7_dek(o[n].name, o[n].anzeige, sizeof o[n].anzeige);
        n++;
    }
    return n;
}

/* Ordner waehlen (nur lesen/schreiben normal). Rueckgabe: 1 ok */
static int ml_imap_waehlen(ml_imap* S, const char* name_roh) {
    static char cmd[300], q[260];
    ml_quote(q, sizeof q, name_roh);
    ml_kopie(cmd, "SELECT ", sizeof cmd); ml_anh(cmd, q, sizeof cmd);
    int r = ml_imap_cmd(S, cmd);
    if (r <= 0) return r;
    S->exists = 0; S->uidvalidity = 0; S->uidnext = 0;
    size_t pos = 0, a, e;
    while (ml_ab_zeile(S->ab, S->ab_n, &pos, &a, &e)) {
        const uint8_t* p = S->ab; size_t i = a + 2;
        if (e - a < 4 || p[a] != '*') continue;
        if (p[i] >= '0' && p[i] <= '9') { uint32_t v = ml_zahl(p, e, &i); ml_ueberspring(p, e, &i); if (e - i >= 6 && p[i] == 'E' && p[i + 1] == 'X' && p[i + 2] == 'I') S->exists = v; }
        else if (e - a > 20) {
            for (size_t k = a; k + 12 < e; k++) {
                if (p[k] == '[' && ml_beginnt_ci((const char*)p + k + 1, "UIDVALIDITY ")) { size_t j = k + 13; S->uidvalidity = ml_zahl(p, e, &j); }
                if (p[k] == '[' && ml_beginnt_ci((const char*)p + k + 1, "UIDNEXT ")) { size_t j = k + 9; S->uidnext = ml_zahl(p, e, &j); }
            }
        }
    }
    return 1;
}

static uint8_t ml_flags_lesen(const uint8_t* p, size_t e, size_t* i) {
    uint8_t f = 0;
    if (*i < e && p[*i] == '(') {
        (*i)++;
        while (*i < e && p[*i] != ')') {
            char at[24]; int al = 0; while (*i < e && p[*i] != ' ' && p[*i] != ')') { if (al < 23) at[al++] = (char)p[*i]; (*i)++; }
            at[al] = 0;
            if (ml_gleich_ci(at, "\\Seen")) f |= ML_F_SEEN; else if (ml_gleich_ci(at, "\\Answered")) f |= ML_F_ANSWERED;
            else if (ml_gleich_ci(at, "\\Flagged")) f |= ML_F_FLAGGED; else if (ml_gleich_ci(at, "\\Deleted")) f |= ML_F_DELETED; else if (ml_gleich_ci(at, "\\Draft")) f |= ML_F_DRAFT;
            ml_ueberspring(p, e, i);
        }
        if (*i < e) (*i)++;
    }
    return f;
}

typedef struct { uint32_t seq, uid, groesse; uint8_t flags; const uint8_t* daten; size_t daten_n; int hat_daten; } ml_fetchzeile;

/* Eine "* n FETCH (...)"-Zeile zerlegen. Rueckgabe 1 = ok */
static int ml_fetch_zeile(const uint8_t* p, size_t a, size_t e, ml_fetchzeile* f) {
    memset(f, 0, sizeof *f);
    size_t i = a;
    if (e - a < 12 || p[i] != '*') return 0;
    i += 2;
    if (!(p[i] >= '0' && p[i] <= '9')) return 0;
    f->seq = ml_zahl(p, e, &i); ml_ueberspring(p, e, &i);
    if (!(e - i > 6 && ml_beginnt_ci((const char*)p + i, "FETCH"))) return 0;
    i += 5; ml_ueberspring(p, e, &i);
    if (i >= e || p[i] != '(') return 0;
    i++;
    while (i < e && p[i] != ')') {
        ml_ueberspring(p, e, &i);
        char nm[24]; int nl = 0;
        while (i < e && p[i] != ' ' && p[i] != '[' && p[i] != '(' && p[i] != ')') { if (nl < 23) nm[nl++] = (char)p[i]; i++; }
        nm[nl] = 0;
        if (ml_gleich_ci(nm, "UID")) { ml_ueberspring(p, e, &i); f->uid = ml_zahl(p, e, &i); }
        else if (ml_gleich_ci(nm, "FLAGS")) { ml_ueberspring(p, e, &i); f->flags = ml_flags_lesen(p, e, &i); }
        else if (ml_gleich_ci(nm, "RFC822.SIZE")) { ml_ueberspring(p, e, &i); f->groesse = ml_zahl(p, e, &i); }
        else if (ml_gleich_ci(nm, "BODY") || ml_gleich_ci(nm, "RFC822") || ml_gleich_ci(nm, "BODY.PEEK")) {
            if (i < e && p[i] == '[') { while (i < e && p[i] != ']') i++; if (i < e) i++; }
            if (i < e && p[i] == '<') { while (i < e && p[i] != '>') i++; if (i < e) i++; }
            ml_ueberspring(p, e, &i);
            if (i < e && p[i] == '{') {
                size_t j = i + 1; uint32_t len = ml_zahl(p, e, &j);
                while (j < e && p[j] != '\n') j++;
                j++;
                if (j > e) j = e;
                size_t avail = e - j; size_t dl = len; if (dl > avail) dl = avail;
                f->daten = p + j; f->daten_n = dl; f->hat_daten = 1;
                i = j + dl;
                /* Rest der Zeile (z. B. ")") folgt nach dem Literal */
            } else if (i < e && p[i] == '"') { i++; size_t s = i; while (i < e && p[i] != '"') i++; f->daten = p + s; f->daten_n = i - s; f->hat_daten = 1; if (i < e) i++; }
            else { while (i < e && p[i] != ' ' && p[i] != ')') i++; }     /* NIL */
        } else { /* unbekanntes Element: bis zum naechsten Leerzeichen/Ende */
            ml_ueberspring(p, e, &i);
            if (i < e && p[i] == '(') { int d = 0; while (i < e) { if (p[i] == '(') d++; if (p[i] == ')') { d--; if (d == 0) { i++; break; } } i++; } }
            else if (i < e && p[i] == '"') { i++; while (i < e && p[i] != '"') i++; if (i < e) i++; }
            else while (i < e && p[i] != ' ' && p[i] != ')') i++;
        }
        ml_ueberspring(p, e, &i);
    }
    return 1;
}

static void ml_kopf_fuellen(ml_kopf* k, const uint8_t* h, size_t hn) {
    char t[900], n2[200];
    k->von[0] = k->betreff[0] = k->datum[0] = 0;
    if (ml_hdr_hole(h, hn, "From", t, sizeof t)) { char d[300]; ml_hdr_dek(t, d, sizeof d); ml_adresse_zerlegen(d, n2, sizeof n2, 0, 0); ml_kopie(k->von, n2, sizeof k->von); }
    if (ml_hdr_hole(h, hn, "Subject", t, sizeof t)) { char d[300]; ml_hdr_dek(t, d, sizeof d); ml_kopie(k->betreff, d, sizeof k->betreff); }
    if (ml_hdr_hole(h, hn, "Date", t, sizeof t)) ml_datum_kurz(t, k->datum, sizeof k->datum);
}

static int ml_kopf_nach_uid(const void* a, const void* b) { (void)a; (void)b; return 0; }

/* Kopfzeilen laden. set = Sequenznummern-Bereich ("17:116") oder UID-Liste (uid = 1). Rueckgabe: Anzahl */
static int ml_imap_kopfzeilen(ml_imap* S, const char* set, int uid, ml_kopf* out, int max) {
    static char cmd[1500];
    ml_kopie(cmd, uid ? "UID FETCH " : "FETCH ", sizeof cmd); ml_anh(cmd, set, sizeof cmd);
    ml_anh(cmd, " (UID FLAGS RFC822.SIZE BODY.PEEK[HEADER.FIELDS (FROM SUBJECT DATE)])", sizeof cmd);
    int r = ml_imap_cmd(S, cmd);
    if (r <= 0) return r < 0 ? -1 : -2;
    int n = 0; size_t pos = 0, a, e;
    while (ml_ab_zeile(S->ab, S->ab_n, &pos, &a, &e) && n < max) {
        ml_fetchzeile f;
        if (!ml_fetch_zeile(S->ab, a, e, &f)) continue;
        memset(&out[n], 0, sizeof out[n]);
        out[n].uid = f.uid; out[n].seq = f.seq; out[n].groesse = f.groesse; out[n].flags = f.flags;
        if (f.hat_daten) ml_kopf_fuellen(&out[n], f.daten, f.daten_n);
        n++;
    }
    (void)ml_kopf_nach_uid;
    return n;
}

/* Suche (TEXT) -> UID-Liste als "u1,u2,..." (die letzten maxn), Rueckgabe Anzahl, 0 = nichts, <0 Fehler */
static int ml_imap_suchen(ml_imap* S, const char* text, char* uidliste, int uidmax, int maxn) {
    static char cmd[600], q[400]; uint8_t u8[200];
    size_t ul = ml_latin1_utf8((const uint8_t*)text, (size_t)ml_len(text), u8, 190); u8[ul] = 0;
    int ascii = 1; for (size_t i = 0; i < ul; i++) if (u8[i] >= 0x80) ascii = 0;
    ml_quote(q, sizeof q, (const char*)u8);
    ml_kopie(cmd, "UID SEARCH ", sizeof cmd); if (!ascii) ml_anh(cmd, "CHARSET UTF-8 ", sizeof cmd);
    ml_anh(cmd, "TEXT ", sizeof cmd); ml_anh(cmd, q, sizeof cmd);
    int r = ml_imap_cmd(S, cmd);
    if (r <= 0) return r < 0 ? -1 : -2;
    static uint32_t ids[4096]; int n = 0; size_t pos = 0, a, e;
    while (ml_ab_zeile(S->ab, S->ab_n, &pos, &a, &e)) {
        const uint8_t* p = S->ab;
        if (!(e - a >= 8 && p[a] == '*' && ml_beginnt_ci((const char*)p + a + 2, "SEARCH"))) continue;
        size_t i = a + 8;
        while (i < e) { ml_ueberspring(p, e, &i); if (i < e && p[i] >= '0' && p[i] <= '9') { uint32_t v = ml_zahl(p, e, &i); if (n < 4096) ids[n++] = v; } else break; }
    }
    int von = n > maxn ? n - maxn : 0;
    int o = 0; uidliste[0] = 0;
    for (int k = n - 1; k >= von; k--) { char z[16]; z[0] = 0; ml_anh_zahl(z, ids[k], sizeof z); int zl = ml_len(z); if (o + zl + 2 >= uidmax) break; if (o) uidliste[o++] = ','; for (int j = 0; j < zl; j++) uidliste[o++] = z[j]; uidliste[o] = 0; }
    return n - von;
}

/* Ganze Nachricht holen (hoechstens maxbytes). raw/raw_n zeigen in den Antwortpuffer. Rueckgabe 1 ok */
static int ml_imap_holen(ml_imap* S, uint32_t uid, size_t maxbytes, const uint8_t** raw, size_t* raw_n, int* gekuerzt) {
    static char cmd[120]; cmd[0] = 0;
    ml_kopie(cmd, "UID FETCH ", sizeof cmd); ml_anh_zahl(cmd, uid, sizeof cmd);
    ml_anh(cmd, " (UID BODY.PEEK[]<0.", sizeof cmd); ml_anh_zahl(cmd, maxbytes, sizeof cmd); ml_anh(cmd, ">)", sizeof cmd);
    int r = ml_imap_cmd(S, cmd);
    if (r <= 0) return r;
    size_t pos = 0, a, e;
    while (ml_ab_zeile(S->ab, S->ab_n, &pos, &a, &e)) {
        ml_fetchzeile f;
        if (ml_fetch_zeile(S->ab, a, e, &f) && f.hat_daten) { *raw = f.daten; *raw_n = f.daten_n; if (gekuerzt) *gekuerzt = S->ab_gekuerzt || f.daten_n >= maxbytes; return 1; }
    }
    ml_kopie(S->fehler, "Der Server hat die Nachricht nicht geliefert.", sizeof S->fehler);
    return 0;
}

static int ml_imap_flags(ml_imap* S, uint32_t uid, int hinzu, const char* flag) {
    static char cmd[160]; cmd[0] = 0;
    ml_kopie(cmd, "UID STORE ", sizeof cmd); ml_anh_zahl(cmd, uid, sizeof cmd);
    ml_anh(cmd, hinzu ? " +FLAGS.SILENT (" : " -FLAGS.SILENT (", sizeof cmd); ml_anh(cmd, flag, sizeof cmd); ml_anh(cmd, ")", sizeof cmd);
    return ml_imap_cmd(S, cmd);
}
/* Loeschen: mit papierkorb (roher Ordnername) erst dorthin kopieren; ohne = endgueltig */
static int ml_imap_loeschen(ml_imap* S, uint32_t uid, const char* papierkorb) {
    static char cmd[400], q[260];
    if (papierkorb && papierkorb[0]) {
        cmd[0] = 0; ml_kopie(cmd, "UID COPY ", sizeof cmd); ml_anh_zahl(cmd, uid, sizeof cmd); ml_anh(cmd, " ", sizeof cmd);
        ml_quote(q, sizeof q, papierkorb); ml_anh(cmd, q, sizeof cmd);
        int r = ml_imap_cmd(S, cmd); if (r <= 0) return r;
    }
    int r = ml_imap_flags(S, uid, 1, "\\Deleted"); if (r <= 0) return r;
    if (S->hat_uidplus) { cmd[0] = 0; ml_kopie(cmd, "UID EXPUNGE ", sizeof cmd); ml_anh_zahl(cmd, uid, sizeof cmd); return ml_imap_cmd(S, cmd); }
    return ml_imap_cmd(S, "EXPUNGE");
}
/* Nachricht in einen Ordner legen (APPEND mit Literal) */
static int ml_imap_ablegen(ml_imap* S, const char* ordner_roh, const char* flags, const uint8_t* d, size_t n) {
    static char cmd[400], q[260], z[2048]; ml_tr* t = S->t;
    ml_quote(q, sizeof q, ordner_roh);
    char tag[8]; int tn = ++S->tagn; tag[0] = 'A'; tag[1] = (char)('0' + tn / 1000 % 10); tag[2] = (char)('0' + tn / 100 % 10); tag[3] = (char)('0' + tn / 10 % 10); tag[4] = (char)('0' + tn % 10); tag[5] = 0;
    cmd[0] = 0; ml_kopie(cmd, tag, sizeof cmd); ml_anh(cmd, " APPEND ", sizeof cmd); ml_anh(cmd, q, sizeof cmd);
    if (flags && flags[0]) { ml_anh(cmd, " (", sizeof cmd); ml_anh(cmd, flags, sizeof cmd); ml_anh(cmd, ")", sizeof cmd); }
    ml_anh(cmd, " {", sizeof cmd); ml_anh_zahl(cmd, n, sizeof cmd); ml_anh(cmd, "}\r\n", sizeof cmd);
    S->fehler[0] = 0;
    if (ml_tr_text(t, cmd)) { ml_kopie(S->fehler, t->fehler, sizeof S->fehler); return -1; }
    int l;
    for (;;) { l = ml_tr_zeile(t, z, sizeof z); if (l < 0) { ml_kopie(S->fehler, t->fehler, sizeof S->fehler); return -1; } if (z[0] == '+') break; if (z[0] == 'A' && z[5] == ' ') { ml_imap_fehlertext(S, z + 6); return 0; } }
    if (ml_tr_senden(t, d, n) || ml_tr_text(t, "\r\n")) { ml_kopie(S->fehler, t->fehler, sizeof S->fehler); return -1; }
    for (;;) {
        l = ml_tr_zeile(t, z, sizeof z); if (l < 0) { ml_kopie(S->fehler, t->fehler, sizeof S->fehler); return -1; }
        if (z[0] == 'A' && z[1] == tag[1] && z[2] == tag[2] && z[3] == tag[3] && z[4] == tag[4] && z[5] == ' ') { if (z[6] == 'O' && z[7] == 'K') return 1; ml_imap_fehlertext(S, z + 6); return 0; }
    }
}
static void ml_imap_ende(ml_imap* S) { if (!S->t->tot) ml_imap_cmd(S, "LOGOUT"); }

/* ═══════════════════════ Teil 4: SMTP + Nachricht bauen ═══════════════════════ */

typedef struct { ml_tr* t; char fehler[220]; int code; } ml_smtp;

/* Antwort lesen (auch mehrzeilig); zeilen (optional) = alle Zeilen untereinander. Rueckgabe: Code (z. B. 250), -1 Transportfehler */
static int ml_smtp_antwort(ml_smtp* S, char* alle, int amax) {
    static char z[2048]; int o = 0;
    if (alle && amax) alle[0] = 0;
    for (;;) {
        int l = ml_tr_zeile(S->t, z, sizeof z);
        if (l < 0) { ml_kopie(S->fehler, S->t->fehler, sizeof S->fehler); return -1; }
        if (alle) { for (int i = 0; i < l && o < amax - 2; i++) alle[o++] = z[i]; alle[o++] = '\n'; alle[o] = 0; }
        if (l >= 3 && z[0] >= '0' && z[0] <= '9') {
            int code = (z[0] - '0') * 100 + (z[1] - '0') * 10 + (z[2] - '0');
            if (l == 3 || z[3] == ' ') { ml_kopie(S->fehler, l > 4 ? z + 4 : z, sizeof S->fehler); S->code = code; return code; }
        } else { ml_kopie(S->fehler, z, sizeof S->fehler); }
    }
}
static int ml_smtp_befehl(ml_smtp* S, const char* cmd, char* alle, int amax) {
    if (ml_tr_text(S->t, cmd) || ml_tr_text(S->t, "\r\n")) { ml_kopie(S->fehler, S->t->fehler, sizeof S->fehler); return -1; }
    return ml_smtp_antwort(S, alle, amax);
}

/* Aus "Max <m@x.de>, b@y.de" die reinen Adressen holen. Rueckgabe Anzahl */
static int ml_adressen(const char* in, char adr[][128], int max) {
    int n = 0, i = 0;
    while (in[i] && n < max) {
        int inq = 0, a = i; int lt = -1, gt = -1;
        for (; in[i] && (in[i] != ',' || inq); i++) { if (in[i] == '"') inq = !inq; if (!inq && in[i] == '<' && lt < 0) lt = i; if (!inq && in[i] == '>' && lt >= 0 && gt < 0) gt = i; }
        int s, e;
        if (lt >= 0 && gt > lt) { s = lt + 1; e = gt; } else { s = a; e = i; while (s < e && in[s] == ' ') s++; while (e > s && in[e - 1] == ' ') e--; }
        int o = 0; for (int k = s; k < e && o < 127; k++) adr[n][o++] = in[k];
        adr[n][o] = 0;
        int at = 0; for (int k = 0; adr[n][k]; k++) if (adr[n][k] == '@') at = 1;
        if (at) n++;
        if (in[i] == ',') i++;
    }
    return n;
}

/* Senden. Rueckgabe: 1 ok, 0 abgelehnt (fehler), -1 Transportfehler */
static int ml_smtp_senden(ml_smtp* S, ml_tr* t, const char* ehlo, const char* user, const char* pass, const char* von, char empf[][128], int nempf, const uint8_t* d, size_t n) {
    memset(S, 0, sizeof *S); S->t = t; ml_tr_init(t);
    static char caps[1200], cmd[2200];
    int c = ml_smtp_antwort(S, 0, 0);
    if (c < 0) return -1; if (c != 220) return 0;
    cmd[0] = 0; ml_kopie(cmd, "EHLO ", sizeof cmd); ml_anh(cmd, ehlo, sizeof cmd);
    c = ml_smtp_befehl(S, cmd, caps, sizeof caps);
    if (c < 0) return -1;
    if (t->starttls && c == 250) {
        c = ml_smtp_befehl(S, "STARTTLS", 0, 0);
        if (c < 0) return -1;
        if (c != 220) { ml_kopie(S->fehler, "Der Server hat STARTTLS abgelehnt.", sizeof S->fehler); return 0; }
        if (!ml_tr_hochstufen(t, S->fehler, sizeof S->fehler)) return -1;
        cmd[0] = 0; ml_kopie(cmd, "EHLO ", sizeof cmd); ml_anh(cmd, ehlo, sizeof cmd);
        c = ml_smtp_befehl(S, cmd, caps, sizeof caps);
        if (c < 0) return -1;
    }
    if (c != 250) { cmd[0] = 0; ml_kopie(cmd, "HELO ", sizeof cmd); ml_anh(cmd, ehlo, sizeof cmd); c = ml_smtp_befehl(S, cmd, caps, sizeof caps); if (c < 0) return -1; if (c != 250) return 0; caps[0] = 0; }
    if (user[0]) {
        int plain = ml_suche_ci(caps, "AUTH") && ml_suche_ci(caps, "PLAIN");
        int login = ml_suche_ci(caps, "AUTH") && ml_suche_ci(caps, "LOGIN");
        if (!plain && !login && !ml_suche_ci(caps, "AUTH")) { ml_kopie(S->fehler, "Der Server bietet keine Anmeldung an.", sizeof S->fehler); return 0; }
        if (ml_ist_token(pass)) {
            static char bo[2000]; ml_xoauth2_text(user, pass + 1, bo, sizeof bo);
            cmd[0] = 0; ml_kopie(cmd, "AUTH XOAUTH2 ", sizeof cmd); ml_anh(cmd, bo, sizeof cmd);
            c = ml_smtp_befehl(S, cmd, 0, 0);
            if (c == 334) c = ml_smtp_befehl(S, "", 0, 0);   /* Fehler-Challenge leer beantworten, danach kommt die Absage */
            if (c < 0) return -1; if (c != 235) return 0;
        } else if (plain || !login) {
            static char b[1000]; ml_b64_text(user, pass, b, sizeof b);
            cmd[0] = 0; ml_kopie(cmd, "AUTH PLAIN ", sizeof cmd); ml_anh(cmd, b, sizeof cmd);
            c = ml_smtp_befehl(S, cmd, 0, 0);
            if (c < 0) return -1; if (c != 235) return 0;
        } else {
            uint8_t u8[260], p8[260]; static char b[400];
            size_t ul = ml_latin1_utf8((const uint8_t*)user, (size_t)ml_len(user), u8, 250), pl = ml_latin1_utf8((const uint8_t*)pass, (size_t)ml_len(pass), p8, 250);
            c = ml_smtp_befehl(S, "AUTH LOGIN", 0, 0); if (c < 0) return -1; if (c != 334) return 0;
            ml_b64_kod(u8, ul, b, sizeof b, 0); c = ml_smtp_befehl(S, b, 0, 0); if (c < 0) return -1; if (c != 334) return 0;
            ml_b64_kod(p8, pl, b, sizeof b, 0); c = ml_smtp_befehl(S, b, 0, 0); if (c < 0) return -1; if (c != 235) return 0;
        }
    }
    cmd[0] = 0; ml_kopie(cmd, "MAIL FROM:<", sizeof cmd); ml_anh(cmd, von, sizeof cmd); ml_anh(cmd, ">", sizeof cmd);
    c = ml_smtp_befehl(S, cmd, 0, 0); if (c < 0) return -1; if (c != 250) return 0;
    for (int i = 0; i < nempf; i++) {
        cmd[0] = 0; ml_kopie(cmd, "RCPT TO:<", sizeof cmd); ml_anh(cmd, empf[i], sizeof cmd); ml_anh(cmd, ">", sizeof cmd);
        c = ml_smtp_befehl(S, cmd, 0, 0); if (c < 0) return -1; if (c != 250 && c != 251) return 0;
    }
    c = ml_smtp_befehl(S, "DATA", 0, 0); if (c < 0) return -1; if (c != 354) return 0;
    /* Daten mit Punkt-Verdopplung am Zeilenanfang; Zeilenenden sind bereits CRLF */
    size_t start = 0; int zeilenanfang = 1;
    for (size_t i = 0; i < n; i++) {
        if (zeilenanfang && d[i] == '.') {
            if (ml_tr_senden(t, d + start, i - start) || ml_tr_text(t, ".")) { ml_kopie(S->fehler, t->fehler, sizeof S->fehler); return -1; }
            start = i;
        }
        zeilenanfang = (d[i] == '\n');
    }
    if (ml_tr_senden(t, d + start, n - start)) { ml_kopie(S->fehler, t->fehler, sizeof S->fehler); return -1; }
    if (n < 2 || !(d[n - 2] == '\r' && d[n - 1] == '\n')) ml_tr_text(t, "\r\n");
    if (ml_tr_text(t, ".\r\n")) { ml_kopie(S->fehler, t->fehler, sizeof S->fehler); return -1; }
    c = ml_smtp_antwort(S, 0, 0); if (c < 0) return -1; if (c != 250) return 0;
    ml_smtp_befehl(S, "QUIT", 0, 0);
    return 1;
}

/* ── Nachricht bauen ── */
typedef struct { const char* name; const uint8_t* daten; size_t n; } ml_sende_anhang;
typedef struct {
    const char* von_name; const char* von_adr; const char* an; const char* cc; const char* betreff;
    const char* text;                 /* Latin-1, \n als Zeilenende */
    const char* antwort_msgid; const char* references;
    const ml_sende_anhang* anh; int n_anh;
    int jahr, mon, tag, std, min, sek;   /* Zeitpunkt (Systemuhr) */
    uint32_t zufall;
} ml_entwurf;

static int ml_ist_ascii(const char* s) { for (; *s; s++) if ((uint8_t)*s >= 0x80) return 0; return 1; }
/* Kopfwert mit Nicht-ASCII als "=?UTF-8?B?...?=" anhaengen (ein Wort, bis ca. 40 Zeichen je Stueck) */
static void ml_kopfwert_kodieren(char* out, int max, const char* s) {
    if (ml_ist_ascii(s)) { ml_anh(out, s, max); return; }
    int len = ml_len(s), i = 0, erste = 1;
    while (i < len) {
        int k = len - i; if (k > 30) k = 30;
        uint8_t u[200]; size_t ul = ml_latin1_utf8((const uint8_t*)s + i, (size_t)k, u, sizeof u);
        char b[320]; ml_b64_kod(u, ul, b, sizeof b, 0);
        if (!erste) ml_anh(out, "\r\n ", max);
        ml_anh(out, "=?UTF-8?B?", max); ml_anh(out, b, max); ml_anh(out, "?=", max);
        erste = 0; i += k;
    }
}
/* Adressliste: Anzeigenamen mit Umlauten kodieren, Adressen bleiben */
static void ml_adressliste_kodieren(char* out, int max, const char* in) {
    int i = 0;
    while (in[i]) {
        int inq = 0, a = i;
        for (; in[i] && (in[i] != ',' || inq); i++) if (in[i] == '"') inq = !inq;
        char eintrag[260]; int el = i - a; if (el > 259) el = 259;
        for (int k = 0; k < el; k++) eintrag[k] = in[a + k];
        eintrag[el] = 0;
        int lt = -1; for (int k = 0; eintrag[k]; k++) if (eintrag[k] == '<') { lt = k; break; }
        if (ml_len(out)) ml_anh(out, ", ", max);
        int s = 0; while (eintrag[s] == ' ') s++;
        if (lt > s && !ml_ist_ascii(eintrag)) {
            char name[200]; int nl = 0; for (int k = s; k < lt && nl < 199; k++) name[nl++] = eintrag[k];
            while (nl > 0 && name[nl - 1] == ' ') nl--; name[nl] = 0;
            { int a2 = 0, e2 = nl; if (name[0] == '"' && name[nl - 1] == '"' && nl > 1) { a2 = 1; e2 = nl - 1; } char n2[200]; int o = 0; for (int k = a2; k < e2; k++) n2[o++] = name[k]; n2[o] = 0; ml_kopfwert_kodieren(out, max, n2); }
            ml_anh(out, " ", max); ml_anh(out, eintrag + lt, max);
        } else ml_anh(out, eintrag + s, max);
        if (in[i] == ',') i++;
    }
}
static void ml_zahl2(char* o, int v) { o[0] = (char)('0' + v / 10 % 10); o[1] = (char)('0' + v % 10); o[2] = 0; }

/* Nachricht nach out (CRLF-Zeilenenden). Rueckgabe: Laenge, 0 = zu gross */
static size_t ml_bauen(const ml_entwurf* E, uint8_t* out, size_t cap) {
    static const char* WT[7] = { "Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun" };
    static const char* MN[12] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    size_t o = 0;
#define ML_PUT(s) do { const char* _s = (s); size_t _l = (size_t)ml_len(_s); if (o + _l >= cap) return 0; memcpy(out + o, _s, _l); o += _l; } while (0)
    static char h[1500];
    /* Wochentag (Zeller) */
    int y = E->jahr, m = E->mon, dd = E->tag; if (m < 3) { m += 12; y--; }
    int wt = (dd + (13 * (m + 1)) / 5 + y % 100 + (y % 100) / 4 + (y / 100) / 4 + 5 * (y / 100)) % 7;   /* 0 = Sa */
    wt = (wt + 5) % 7;   /* 0 = Mo */
    ML_PUT("Date: "); ML_PUT(WT[wt]); ML_PUT(", ");
    { char z[8]; z[0] = 0; ml_anh_zahl(z, (uint64_t)E->tag, sizeof z); ML_PUT(z); ML_PUT(" "); ML_PUT(MN[(E->mon - 1 + 12) % 12]); ML_PUT(" "); z[0] = 0; ml_anh_zahl(z, (uint64_t)E->jahr, sizeof z); ML_PUT(z); ML_PUT(" ");
      char t2[4]; ml_zahl2(t2, E->std); ML_PUT(t2); ML_PUT(":"); ml_zahl2(t2, E->min); ML_PUT(t2); ML_PUT(":"); ml_zahl2(t2, E->sek); ML_PUT(t2); ML_PUT(" -0000\r\n"); }
    h[0] = 0; ml_kopie(h, "From: ", sizeof h);
    { char tmp[300]; tmp[0] = 0;
      if (E->von_name && E->von_name[0]) { ml_kopfwert_kodieren(tmp, sizeof tmp, E->von_name); ml_anh(h, tmp, sizeof h); ml_anh(h, " <", sizeof h); ml_anh(h, E->von_adr, sizeof h); ml_anh(h, ">", sizeof h); }
      else ml_anh(h, E->von_adr, sizeof h); }
    ML_PUT(h); ML_PUT("\r\n");
    h[0] = 0; ml_adressliste_kodieren(h, sizeof h, E->an); ML_PUT("To: "); ML_PUT(h); ML_PUT("\r\n");
    if (E->cc && E->cc[0]) { h[0] = 0; ml_adressliste_kodieren(h, sizeof h, E->cc); ML_PUT("Cc: "); ML_PUT(h); ML_PUT("\r\n"); }
    h[0] = 0; ml_kopfwert_kodieren(h, sizeof h, E->betreff); ML_PUT("Subject: "); ML_PUT(h); ML_PUT("\r\n");
    { const char* at = E->von_adr; while (*at && *at != '@') at++;
      ML_PUT("Message-ID: <"); char z[16]; z[0] = 0; ml_anh_zahl(z, E->zufall, sizeof z); ML_PUT(z); ML_PUT("."); z[0] = 0; ml_anh_zahl(z, (uint64_t)E->jahr * 10000000000ULL / 10000000000ULL * 0 + (uint64_t)E->tag * 86400 + (uint64_t)E->std * 3600 + (uint64_t)E->min * 60 + (uint64_t)E->sek, sizeof z); ML_PUT(z);
      ML_PUT(*at ? at : "@win95os.local"); ML_PUT(">\r\n"); }
    if (E->antwort_msgid && E->antwort_msgid[0]) {
        ML_PUT("In-Reply-To: "); ML_PUT(E->antwort_msgid); ML_PUT("\r\nReferences: ");
        if (E->references && E->references[0]) { ML_PUT(E->references); ML_PUT(" "); }
        ML_PUT(E->antwort_msgid); ML_PUT("\r\n");
    }
    ML_PUT("MIME-Version: 1.0\r\nUser-Agent: Win95OS-EMail/1.0\r\n");
    int mit_anh = E->n_anh > 0;
    char grenze[48]; ml_kopie(grenze, "=_Win95OS_", sizeof grenze); ml_anh_zahl(grenze, E->zufall, sizeof grenze); ml_anh(grenze, "_", sizeof grenze); ml_anh_zahl(grenze, (uint64_t)E->sek * 61 + E->min, sizeof grenze);
    if (mit_anh) { ML_PUT("Content-Type: multipart/mixed; boundary=\""); ML_PUT(grenze); ML_PUT("\"\r\n\r\n--"); ML_PUT(grenze); ML_PUT("\r\n"); }
    /* Textteil: ASCII und kurze Zeilen -> 7bit, sonst UTF-8 + Base64 */
    int ascii = ml_ist_ascii(E->text), langzeile = 0;
    { int z = 0; for (const char* s = E->text; *s; s++) { if (*s == '\n') z = 0; else if (++z > 900) langzeile = 1; } }
    if (ascii && !langzeile) {
        ML_PUT("Content-Type: text/plain; charset=us-ascii\r\nContent-Transfer-Encoding: 7bit\r\n\r\n");
        for (const char* s = E->text; *s; s++) { if (*s == '\r') continue; if (*s == '\n') ML_PUT("\r\n"); else { if (o + 1 >= cap) return 0; out[o++] = (uint8_t)*s; } }
        ML_PUT("\r\n");
    } else {
        ML_PUT("Content-Type: text/plain; charset=utf-8\r\nContent-Transfer-Encoding: base64\r\n\r\n");
        size_t tl = (size_t)ml_len(E->text);
        if (o + tl * 4 + 64 >= cap) return 0;
        /* \n -> \r\n, dann UTF-8, dann Base64: Arbeitspuffer am Ende des Ausgabepuffers */
        uint8_t* w = out + cap - (tl * 3 + 16) * 1; if (w < out + o + tl * 2) return 0;
        size_t u = 0;
        for (size_t i = 0; i < tl; i++) { uint8_t c = (uint8_t)E->text[i]; if (c == '\r') continue; if (c == '\n') { u += ml_latin1_utf8((const uint8_t*)"\r", 1, w + u, 8); u += ml_latin1_utf8((const uint8_t*)"\n", 1, w + u, 8); } else u += ml_latin1_utf8(&c, 1, w + u, 8); }
        size_t bl = ml_b64_kod(w, u, (char*)out + o, cap - o, 1);
        o += bl; ML_PUT("\r\n");
    }
    for (int i = 0; i < E->n_anh; i++) {
        ML_PUT("\r\n--"); ML_PUT(grenze); ML_PUT("\r\nContent-Type: application/octet-stream; name=\"");
        { char nm[200]; nm[0] = 0; ml_kopfwert_kodieren(nm, sizeof nm, E->anh[i].name); ML_PUT(nm); ML_PUT("\"\r\nContent-Disposition: attachment; filename=\""); ML_PUT(nm); }
        ML_PUT("\"\r\nContent-Transfer-Encoding: base64\r\n\r\n");
        if (o + E->anh[i].n * 4 / 3 + E->anh[i].n / 57 * 2 + 16 >= cap) return 0;
        o += ml_b64_kod(E->anh[i].daten, E->anh[i].n, (char*)out + o, cap - o, 1);
        ML_PUT("\r\n");
    }
    if (mit_anh) { ML_PUT("\r\n--"); ML_PUT(grenze); ML_PUT("--\r\n"); }
#undef ML_PUT
    return o;
}

#endif /* MAILLIB_H */
