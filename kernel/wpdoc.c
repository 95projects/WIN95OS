/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "wpdoc.h"
#include "heap.h"
#include "string.h"

/* ═══ Dokument ═══ */

void wpd_leeren(struct wpd* d) { d->len = 0; d->t[0] = 0; d->nab = 1; memset(d->ab, 0, WPD_MAX_ABS); }

void wpd_frei(struct wpd* d) {
    if (d->t) kfree(d->t);
    if (d->at) kfree(d->at);
    if (d->pt) kfree(d->pt);
    if (d->ab) kfree(d->ab);
    d->t = 0; d->at = d->pt = d->ab = 0; d->len = 0; d->nab = 0;
}

int wpd_neu(struct wpd* d) {
    d->t = (char*)kmalloc(WPD_MAX_ZEICHEN + 1);
    d->at = (uint8_t*)kmalloc(WPD_MAX_ZEICHEN + 1);
    d->pt = (uint8_t*)kmalloc(WPD_MAX_ZEICHEN + 1);
    d->ab = (uint8_t*)kmalloc(WPD_MAX_ABS);
    if (!d->t || !d->at || !d->pt || !d->ab) { wpd_frei(d); return -1; }
    wpd_leeren(d);
    return 0;
}

int wpd_absatz(const struct wpd* d, int pos) {
    int p = 0;
    for (int i = 0; i < pos && i < d->len; i++) if (d->t[i] == '\n') p++;
    return p;
}

int wpd_ersetzen(struct wpd* d, int a, int e, const char* s, const uint8_t* at, const uint8_t* pt,
                 uint8_t def_at, uint8_t def_pt, int n) {
    if (a < 0) a = 0;
    if (e > d->len) e = d->len;
    if (e < a) e = a;
    int p = wpd_absatz(d, a), weg = 0;
    for (int i = a; i < e; i++) if (d->t[i] == '\n') weg++;

    /* so viel wie passt */
    int platz = WPD_MAX_ZEICHEN - (d->len - (e - a));
    int k = 0, neu = 0, abs_frei = WPD_MAX_ABS - (d->nab - weg);
    while (k < n && k < platz) {
        if (s[k] == '\n') { if (neu >= abs_frei) break; neu++; }
        k++;
    }

    /* Absatzformate verschieben; neue Absaetze uebernehmen das Format des Absatzes an der Stelle a */
    int rest = d->nab - (p + 1 + weg);
    if (rest > 0 && neu != weg) memmove(d->ab + p + 1 + neu, d->ab + p + 1 + weg, (size_t)rest);
    for (int i = 0; i < neu; i++) d->ab[p + 1 + i] = d->ab[p];
    d->nab += neu - weg;

    int schwanz = d->len - e;
    if (schwanz > 0 && k != e - a) {
        memmove(d->t + a + k, d->t + e, (size_t)schwanz);
        memmove(d->at + a + k, d->at + e, (size_t)schwanz);
        memmove(d->pt + a + k, d->pt + e, (size_t)schwanz);
    }
    for (int i = 0; i < k; i++) {
        d->t[a + i] = s[i];
        d->at[a + i] = at ? at[i] : def_at;
        d->pt[a + i] = pt ? pt[i] : def_pt;
    }
    d->len += k - (e - a);
    d->t[d->len] = 0;
    return k;
}

int wpd_hat_format(const struct wpd* d) {
    for (int i = 0; i < d->len; i++) if (d->at[i] || d->pt[i] != WPD_PT) return 1;
    for (int i = 0; i < d->nab; i++) if (d->ab[i]) return 1;
    return 0;
}

/* ═══ Laden ═══ */

/* Zeichen anhaengen; was nicht passt, wird gezaehlt (ab dem ersten Ueberlauf alles, damit keine Loecher entstehen) */
static void anh(struct wpd* d, struct wpd_info* in, char c, uint8_t at, uint8_t pt) {
    if (in->zeichen_weg || d->len >= WPD_MAX_ZEICHEN || (c == '\n' && d->nab >= WPD_MAX_ABS)) { in->zeichen_weg++; return; }
    d->t[d->len] = c; d->at[d->len] = at; d->pt[d->len] = pt; d->len++; d->t[d->len] = 0;
    if (c == '\n') { d->nab++; d->ab[d->nab - 1] = 0; }
}
static void absatz_setzen(struct wpd* d, const struct wpd_info* in, uint8_t f) { if (!in->zeichen_weg && d->nab > 0) d->ab[d->nab - 1] = f; }
/* der Zeilenumbruch nach dem letzten Absatz gehoert zum Format, nicht zum Text */
static void schluss_nl_weg(struct wpd* d, const struct wpd_info* in) {
    if (!in->zeichen_weg && d->len > 0 && d->t[d->len - 1] == '\n') { d->len--; d->t[d->len] = 0; d->nab--; }
}

/* Unicode/CP1252 -> Zeichensatz des Dokuments */
static void cp_anh(struct wpd* d, struct wpd_info* in, uint32_t c, uint8_t at, uint8_t pt) {
    const char* e = 0;
    if (c == 0x20AC) c = 0x80;
    else if (c == 0x2018 || c == 0x2019 || c == 0x201A || c == 0x2032) e = "'";
    else if (c == 0x201C || c == 0x201D || c == 0x201E || c == 0x2033) e = "\"";
    else if (c == 0x2013 || c == 0x2014 || c == 0x2212 || c == 0x2010 || c == 0x2011) e = "-";
    else if (c == 0x2026) e = "...";
    else if (c == 0x2022) e = "\xB7";
    else if (c == '\t') { anh(d, in, '\t', at, pt); return; }
    else if (c < 32 || (c >= 127 && c < 160) || c > 255) e = "?";
    if (e) { in->ersetzt++; while (*e) anh(d, in, *e++, at, pt); return; }
    anh(d, in, (char)c, at, pt);
}
static uint32_t cp1252(unsigned char b) {
    static const uint16_t t[32] = { 0x20AC, 0xFFFD, 0x201A, 0x192, 0x201E, 0x2026, 0x2020, 0x2021, 0x2C6, 0x2030, 0x160, 0x2039, 0x152, 0xFFFD, 0x17D, 0xFFFD,
                                    0xFFFD, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x2DC, 0x2122, 0x161, 0x203A, 0x153, 0xFFFD, 0x17E, 0x178 };
    return (b >= 0x80 && b < 0xA0) ? t[b - 0x80] : b;
}

/* UTF-8-Folge ab s: Laenge (2..4) oder 0 */
static int u8_folge(const unsigned char* s, long rest, uint32_t* cp) {
    int l; uint32_t c, min;
    if (s[0] >= 0xC2 && s[0] <= 0xDF) { l = 2; c = s[0] & 0x1F; min = 0x80; }
    else if ((s[0] & 0xF0) == 0xE0) { l = 3; c = s[0] & 0x0F; min = 0x800; }
    else if (s[0] >= 0xF0 && s[0] <= 0xF4) { l = 4; c = s[0] & 7; min = 0x10000; }
    else return 0;
    if (l > rest) return 0;
    for (int i = 1; i < l; i++) { if ((s[i] & 0xC0) != 0x80) return 0; c = (c << 6) | (s[i] & 0x3F); }
    if (c < min) return 0;
    *cp = c; return l;
}

static void laden_txt(struct wpd* d, const unsigned char* s, long n, struct wpd_info* in) {
    in->art = WPD_ART_TXT;
    long i = 0;
    if (n >= 3 && s[0] == 0xEF && s[1] == 0xBB && s[2] == 0xBF) { in->utf8 = in->bom = 1; i = 3; }
    if (!in->utf8) {                                /* UTF-8, wenn jedes Zeichen ueber 127 eine gueltige Folge ist */
        int mehr = 0, gut = 1;
        for (long k = 0; k < n && gut; ) {
            if (s[k] < 128) { k++; continue; }
            uint32_t cp; int l = u8_folge(s + k, n - k, &cp);
            if (!l) gut = 0; else { mehr = 1; k += l; }
        }
        in->utf8 = gut && mehr;
    }
    while (i < n) {
        unsigned char c = s[i];
        if (c == '\r') {                             /* CRLF oder einzelnes CR */
            if (i + 1 < n && s[i + 1] == '\n') { in->crlf = 1; i++; continue; }
            anh(d, in, '\n', 0, WPD_PT); i++; continue;
        }
        if (c == '\n') { anh(d, in, '\n', 0, WPD_PT); i++; continue; }
        if (c < 128) { cp_anh(d, in, c, 0, WPD_PT); i++; continue; }
        if (in->utf8) { uint32_t cp = 0xFFFD; int l = u8_folge(s + i, n - i, &cp); if (!l) l = 1; cp_anh(d, in, cp, 0, WPD_PT); i += l; }
        else { cp_anh(d, in, cp1252(c), 0, WPD_PT); i++; }
    }
}

static void laden_wpd(struct wpd* d, const char* s, long n, struct wpd_info* in, int v2) {
    in->art = WPD_ART_WPD;
    long i = 0;
    while (i < n && s[i] != '\n') i++;
    if (i < n) i++;
    while (i < n) {
        uint8_t fmt = 0, at = 0, pt = WPD_PT;
        if (s[i] == 'L' || s[i] == 'M' || s[i] == 'R') { fmt = s[i] == 'M' ? WPD_MITTE : s[i] == 'R' ? WPD_RECHTS : WPD_LINKS; i++; }
        if (v2 && i < n && s[i] == '*') { fmt |= WPD_PUNKT; i++; }
        if (i < n && s[i] == ':') i++;
        absatz_setzen(d, in, fmt);
        while (i < n && s[i] != '\n') {
            if (s[i] == '~' && i + 1 < n) {
                if (v2 && s[i + 1] == '~') { anh(d, in, '~', at, pt); i += 2; continue; }
                if (i + 2 < n && s[i + 2] == '~' && (s[i + 1] == 'F' || s[i + 1] == 'K' || (v2 && s[i + 1] == 'U'))) {
                    at ^= s[i + 1] == 'F' ? WPD_FETT : s[i + 1] == 'K' ? WPD_KURSIV : WPD_UNTER; i += 3; continue;
                }
                if (!v2 && i + 2 < n && s[i + 2] == '~' && s[i + 1] == 'G') { pt = pt == WPD_PT ? 18 : WPD_PT; i += 3; continue; }   /* "Gross" aus WPAD1 */
                if (v2 && s[i + 1] == 'S') {
                    long k = i + 2; int w = 0;
                    while (k < n && s[k] >= '0' && s[k] <= '9' && w < 1000) w = w * 10 + (s[k++] - '0');
                    if (k < n && s[k] == '~' && w >= WPD_PT_MIN && w <= WPD_PT_MAX) { pt = (uint8_t)w; i = k + 1; continue; }
                }
            }
            anh(d, in, s[i], at, pt); i++;
        }
        if (i < n) i++;
        anh(d, in, '\n', 0, pt);
    }
    schluss_nl_weg(d, in);
}

/* ─── RTF ─── */

#define RTF_TIEFE 64
struct rtf_z { uint8_t at, pt, uc, weg; };     /* weg: 0 Text, 1 Ziel ueberspringen, 2 Schrifttabelle, 3 Aufzaehlungstext */

static int gleich(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }

static void laden_rtf(struct wpd* d, const char* s, long n, struct wpd_info* in) {
    in->art = WPD_ART_RTF;
    struct rtf_z st[RTF_TIEFE]; int tiefe = 0, zuviel = 0;
    struct rtf_z z = { 0, WPD_PT, 1, 0 };
    uint8_t abs = 0;                          /* Format des laufenden Absatzes */
    int stern = 0, ueberlesen = 0, schriften = 0, fontname_n = 0;
    char fontname[32]; char liste[16]; int liste_n = 0;
    long i = 0;
#define TEXT(cp) do { if (ueberlesen) ueberlesen--; else if (z.weg == 0) cp_anh(d, in, (cp), z.at, z.pt); \
                      else if (z.weg == 3) { if (liste_n < 15) liste[liste_n++] = (char)(cp); } } while (0)
    while (i < n && s[i]) {
        char c = s[i];
        if (c == '{') { if (tiefe < RTF_TIEFE) st[tiefe++] = z; else zuviel++; stern = 0; ueberlesen = 0; i++; continue; }
        if (c == '}') {
            struct rtf_z alt = z;
            if (zuviel) zuviel--; else if (tiefe > 0) z = st[--tiefe];
            if (alt.weg == 3 && z.weg != 3) {          /* Ende von \pntext / \listtext: Nummer behalten, Punkt wird Aufzaehlung */
                int zahl = 0; for (int k = 0; k < liste_n; k++) if (liste[k] >= '0' && liste[k] <= '9') zahl = 1;
                if (zahl) { for (int k = 0; k < liste_n; k++) cp_anh(d, in, (unsigned char)liste[k], z.at, z.pt); }
                else abs |= WPD_PUNKT;
                liste_n = 0;
            }
            stern = 0; ueberlesen = 0; i++;
            if (tiefe == 0 && !zuviel) break;
            continue;
        }
        if (c == '\r' || c == '\n') { i++; continue; }
        if (c != '\\') {
            if (z.weg == 2) {                          /* Schrifttabelle: Namen zaehlen (Symbol zaehlt nicht) */
                if (c == ';') { fontname[fontname_n] = 0; int sym = 0; for (int k = 0; k + 6 <= fontname_n; k++) if (memcmp(fontname + k, "Symbol", 6) == 0 || memcmp(fontname + k, "ingdin", 6) == 0) sym = 1; if (!sym && fontname_n) schriften++; fontname_n = 0; }
                else if (fontname_n < 31) fontname[fontname_n++] = c;
                i++; continue;
            }
            TEXT(cp1252((unsigned char)c)); i++; continue;
        }
        /* Steuerwort */
        i++;
        if (i >= n) break;
        c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) {
            i++;
            if (c == '*') { stern = 1; continue; }
            if (c == '\\' || c == '{' || c == '}') { TEXT((unsigned char)c); continue; }
            if (c == '~') { TEXT(0xA0); continue; }
            if (c == '_') { TEXT('-'); continue; }
            if (c == '\'' && i + 1 < n) {
                int v = 0;
                for (int k = 0; k < 2; k++) { char h = s[i + k]; v = v * 16 + (h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10 : h >= 'A' && h <= 'F' ? h - 'A' + 10 : 0); }
                i += 2;
                if (z.weg != 2) TEXT(cp1252((unsigned char)v));
                continue;
            }
            if (c == '\r' || c == '\n') { if (z.weg == 0) { absatz_setzen(d, in, abs); anh(d, in, '\n', 0, z.pt); absatz_setzen(d, in, abs); } continue; }
            continue;
        }
        char w[24]; int wn = 0;
        while (i < n && ((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= 'A' && s[i] <= 'Z'))) { if (wn < 23) w[wn++] = s[i]; i++; }
        w[wn] = 0;
        int neg = 0, hat = 0; long p = 0;
        if (i < n && s[i] == '-') { neg = 1; i++; }
        while (i < n && s[i] >= '0' && s[i] <= '9') { if (p < 10000000) p = p * 10 + (s[i] - '0'); hat = 1; i++; }
        if (neg) p = -p;
        if (i < n && s[i] == ' ') i++;
        int an = !hat || p != 0;
        int mit_stern = stern; stern = 0;

        if (gleich(w, "bin")) { if (p > 0) i += p < n - i ? p : n - i; continue; }
        if (gleich(w, "pnlvlblt")) { abs |= WPD_PUNKT; absatz_setzen(d, in, abs); continue; }
        if (gleich(w, "pn")) continue;                 /* Inhalt folgt: pnlvlblt oder Nummerierung */
        if (z.weg == 1) continue;
        if (gleich(w, "fonttbl")) { z.weg = 2; continue; }
        if (gleich(w, "pntext") || gleich(w, "listtext")) { z.weg = 3; liste_n = 0; continue; }
        if (gleich(w, "pict") || gleich(w, "shppict") || gleich(w, "nonshppict") || gleich(w, "shp")) { in->ohne |= WPD_OHNE_BILDER; z.weg = 1; continue; }
        if (gleich(w, "object") || gleich(w, "footnote") || gleich(w, "header") || gleich(w, "footer") || gleich(w, "headerl") || gleich(w, "headerr") ||
            gleich(w, "footerl") || gleich(w, "footerr") || gleich(w, "headerf") || gleich(w, "footerf")) { in->ohne |= WPD_OHNE_KOPF; z.weg = 1; continue; }
        if (gleich(w, "colortbl") || gleich(w, "stylesheet") || gleich(w, "info") || gleich(w, "pntxta") || gleich(w, "pntxtb")) { z.weg = 1; continue; }
        if (mit_stern) { z.weg = 1; continue; }        /* unbekanntes Ziel */
        if (z.weg == 2) continue;

        if (gleich(w, "par") || gleich(w, "line") || gleich(w, "sect") || gleich(w, "page")) {
            if (z.weg == 0) { absatz_setzen(d, in, abs); anh(d, in, '\n', 0, z.pt); absatz_setzen(d, in, abs); }
        }
        else if (gleich(w, "pard")) { abs = 0; absatz_setzen(d, in, abs); }
        else if (gleich(w, "plain")) { z.at = 0; z.pt = WPD_PT; }
        else if (gleich(w, "ql")) abs = (uint8_t)(abs & ~WPD_AUSR);
        else if (gleich(w, "qc")) abs = (uint8_t)((abs & ~WPD_AUSR) | WPD_MITTE);
        else if (gleich(w, "qr")) abs = (uint8_t)((abs & ~WPD_AUSR) | WPD_RECHTS);
        else if (gleich(w, "qj")) { abs = (uint8_t)(abs & ~WPD_AUSR); in->ohne |= WPD_OHNE_EFFEKTE; }
        else if (gleich(w, "b")) z.at = (uint8_t)(an ? z.at | WPD_FETT : z.at & ~WPD_FETT);
        else if (gleich(w, "i")) z.at = (uint8_t)(an ? z.at | WPD_KURSIV : z.at & ~WPD_KURSIV);
        else if (gleich(w, "ul") || gleich(w, "uld") || gleich(w, "uldb") || gleich(w, "ulw")) z.at = (uint8_t)(an ? z.at | WPD_UNTER : z.at & ~WPD_UNTER);
        else if (gleich(w, "ulnone")) z.at = (uint8_t)(z.at & ~WPD_UNTER);
        else if (gleich(w, "fs") && hat) { long pt = (p + 1) / 2; z.pt = (uint8_t)(pt < WPD_PT_MIN ? WPD_PT_MIN : pt > WPD_PT_MAX ? WPD_PT_MAX : pt); }
        else if ((gleich(w, "cf") && p > 0) || (gleich(w, "highlight") && p > 0) || ((gleich(w, "strike") || gleich(w, "caps") || gleich(w, "scaps")) && an) ||
                 gleich(w, "super") || gleich(w, "sub")) in->ohne |= WPD_OHNE_EFFEKTE;
        else if (gleich(w, "trowd")) in->ohne |= WPD_OHNE_TABELLEN;
        else if (gleich(w, "cell")) TEXT('\t');
        else if (gleich(w, "row")) { if (z.weg == 0) { anh(d, in, '\n', 0, z.pt); absatz_setzen(d, in, abs); } }
        else if (gleich(w, "tab")) TEXT('\t');
        else if (gleich(w, "bullet")) TEXT(0x2022);
        else if (gleich(w, "lquote")) TEXT(0x2018);
        else if (gleich(w, "rquote")) TEXT(0x2019);
        else if (gleich(w, "ldblquote")) TEXT(0x201C);
        else if (gleich(w, "rdblquote")) TEXT(0x201D);
        else if (gleich(w, "endash")) TEXT(0x2013);
        else if (gleich(w, "emdash")) TEXT(0x2014);
        else if (gleich(w, "uc") && hat && p >= 0 && p < 16) z.uc = (uint8_t)p;
        else if (gleich(w, "u") && hat) {
            uint32_t cp = (uint32_t)(p < 0 ? p + 65536 : p);
            ueberlesen = 0;
            TEXT(cp);
            ueberlesen = z.uc;
        }
    }
#undef TEXT
    schluss_nl_weg(d, in);
    if (schriften > 1) in->ohne |= WPD_OHNE_SCHRIFT;
}

void wpd_laden(struct wpd* d, const char* daten, long n, struct wpd_info* info) {
    memset(info, 0, sizeof *info);
    wpd_leeren(d);
    if (n >= 5 && memcmp(daten, "{\\rtf", 5) == 0) laden_rtf(d, daten, n, info);
    else if (n >= 5 && (memcmp(daten, "WPAD1", 5) == 0 || memcmp(daten, "WPAD2", 5) == 0)) laden_wpd(d, daten, n, info, daten[4] == '2');
    else laden_txt(d, (const unsigned char*)daten, n, info);
}

/* ═══ Speichern ═══ */

struct aus { char* p; long n, cap; int fehl; };
static void b_c(struct aus* a, char c) {
    if (a->fehl) return;
    if (a->n >= a->cap) {
        long nc = a->cap * 2;
        char* np = (char*)kmalloc((size_t)nc);
        if (!np) { a->fehl = 1; return; }
        memcpy(np, a->p, (size_t)a->n); kfree(a->p); a->p = np; a->cap = nc;
    }
    a->p[a->n++] = c;
}
static void b_s(struct aus* a, const char* s) { while (*s) b_c(a, *s++); }
static void b_z(struct aus* a, int v) { char t[12]; int n = 0; do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v); while (n) b_c(a, t[--n]); }

static void schreiben_wpd(const struct wpd* d, struct aus* a) {
    b_s(a, "WPAD2\n");
    int i = 0;
    for (int p = 0; p < d->nab; p++) {
        uint8_t f = d->ab[p], at = 0, pt = WPD_PT;
        b_c(a, (f & WPD_AUSR) == WPD_MITTE ? 'M' : (f & WPD_AUSR) == WPD_RECHTS ? 'R' : 'L');
        if (f & WPD_PUNKT) b_c(a, '*');
        b_c(a, ':');
        for (;; i++) {
            int nl = i >= d->len || d->t[i] == '\n';
            if (nl && i >= d->len) break;               /* letzter Absatz: kein Zeilenumbruch-Zeichen, kein Format dafuer */
            uint8_t na = nl ? at : d->at[i], np = d->pt[i];
            if ((na ^ at) & WPD_FETT) b_s(a, "~F~");
            if ((na ^ at) & WPD_KURSIV) b_s(a, "~K~");
            if ((na ^ at) & WPD_UNTER) b_s(a, "~U~");
            if (np != pt) { b_s(a, "~S"); b_z(a, np); b_c(a, '~'); }
            at = na; pt = np;
            if (nl) { i++; break; }
            if (d->t[i] == '~') b_c(a, '~');
            b_c(a, d->t[i]);
        }
        b_c(a, '\n');
    }
}

static void schreiben_rtf(const struct wpd* d, struct aus* a) {
    static const char hex[] = "0123456789abcdef";
    b_s(a, "{\\rtf1\\ansi\\ansicpg1252\\deff0{\\fonttbl{\\f0\\fswiss Arial;}{\\f1\\fnil\\fcharset2 Symbol;}}\r\n\\viewkind4\\uc1");
    int i = 0;
    for (int p = 0; p < d->nab; p++) {
        uint8_t f = d->ab[p];
        int ende = i; while (ende < d->len && d->t[ende] != '\n') ende++;
        uint8_t at = 0, pt = i < d->len ? d->pt[i] : WPD_PT;
        b_s(a, "\\pard");
        if (f & WPD_PUNKT) b_s(a, "{\\pntext\\f1\\'b7\\tab}{\\*\\pn\\pnlvlblt\\pnf1\\pnindent360{\\pntxtb\\'b7}}\\fi-360\\li360");
        if ((f & WPD_AUSR) == WPD_MITTE) b_s(a, "\\qc");
        if ((f & WPD_AUSR) == WPD_RECHTS) b_s(a, "\\qr");
        b_s(a, "\\plain\\f0\\fs"); b_z(a, pt * 2); b_c(a, ' ');
        for (int k = i; k <= ende; k++) {
            if (k >= d->len) break;
            uint8_t na = k < ende ? d->at[k] : at, np = d->pt[k];
            int wort = 0;
            if ((na ^ at) & WPD_FETT) { b_s(a, (na & WPD_FETT) ? "\\b" : "\\b0"); wort = 1; }
            if ((na ^ at) & WPD_KURSIV) { b_s(a, (na & WPD_KURSIV) ? "\\i" : "\\i0"); wort = 1; }
            if ((na ^ at) & WPD_UNTER) { b_s(a, (na & WPD_UNTER) ? "\\ul" : "\\ulnone"); wort = 1; }
            if (np != pt) { b_s(a, "\\fs"); b_z(a, np * 2); wort = 1; }
            if (wort) b_c(a, ' ');
            at = na; pt = np;
            if (k == ende) break;
            unsigned char c = (unsigned char)d->t[k];
            if (c == '\\' || c == '{' || c == '}') { b_c(a, '\\'); b_c(a, (char)c); }
            else if (c == '\t') b_s(a, "\\tab ");
            else if (c >= 128) { b_s(a, "\\'"); b_c(a, hex[c >> 4]); b_c(a, hex[c & 15]); }
            else b_c(a, (char)c);
        }
        b_s(a, "\\par\r\n");
        i = ende + 1;
    }
    b_s(a, "}\r\n");
}

static void schreiben_txt(const struct wpd* d, const struct wpd_info* art, struct aus* a) {
    int u8 = art && art->utf8;
    if (art && art->bom) b_s(a, "\xEF\xBB\xBF");
    for (int i = 0; i < d->len; i++) {
        unsigned char c = (unsigned char)d->t[i];
        if (c == '\n') { if (art && art->crlf) b_c(a, '\r'); b_c(a, '\n'); }
        else if (u8 && c >= 128) {
            if (c == 0x80) b_s(a, "\xE2\x82\xAC");
            else { b_c(a, (char)(0xC0 | (c >> 6))); b_c(a, (char)(0x80 | (c & 0x3F))); }
        } else b_c(a, (char)c);
    }
}

int wpd_schreiben(const struct wpd* d, const struct wpd_info* art, char** aus, long* n) {
    struct aus a = { 0, 0, d->len + d->len / 4 + 1024, 0 };
    a.p = (char*)kmalloc((size_t)a.cap);
    if (!a.p) return -1;
    enum wpd_art k = art ? art->art : WPD_ART_WPD;
    if (k == WPD_ART_RTF) schreiben_rtf(d, &a);
    else if (k == WPD_ART_TXT) schreiben_txt(d, art, &a);
    else schreiben_wpd(d, &a);
    if (a.fehl) { kfree(a.p); return -1; }
    *aus = a.p; *n = a.n;
    return 0;
}
