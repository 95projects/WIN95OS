/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Bidirektionaler Text und arabische Kontextformen (Nov 2026).
 *
 * Bidi (vereinfachter Unicode-Bidi-Algorithmus, UAX #9): layout_inline.c ordnet die Elemente einer Zeile (Woerter,
 * Leerraum, Bilder) nach ihren Einbettungsebenen um (Regel L2), Text in RTL-Woertern wird von rechts nach links
 * gezeichnet (text.c txt_zeichnen_rtl) und gespiegelte Zeichen wie Klammern werden getauscht. Die Ebenen kommen aus
 * dem ersten starken Zeichen eines Worts (L / R / AL), Zahlen nach RTL-Text bleiben links-nach-rechts (W2/I2),
 * Neutrale nehmen die Richtung ihrer Nachbarn an, wenn beide gleich sind (N1), sonst die des Absatzes (N2).
 * Nicht umgesetzt: explizite Einbettungen (LRE/RLE/LRI/RLI/PDF, unicode-bidi: embed/isolate), Richtungswechsel
 * innerhalb eines Worts ohne Leerraum, Auswahl und Cursor in RTL-Text spiegelverkehrt.
 *
 * Arabische Kontextformen: jeder Buchstabe bekommt je nach Nachbarn seine isolierte, End-, Anfangs- oder Mittelform
 * (Praesentationsformen U+FB50..U+FEFF, die DejaVu Sans enthaelt), Lam + Alef wird zur Ligatur. Echte OpenType-
 * Formung (GSUB) fuer weitere Schriften (Devanagari, Thai-Ligaturen ...) gibt es nicht.
 */
#include "bidi.h"
#include "utf8.h"
#include "bidi_tab.h"

int bidi_klasse(uint32_t c) {
    if (c < 0x21) return BIDI_N;
    if (c < 0x80) {
        if (c >= '0' && c <= '9') return BIDI_EN;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) return BIDI_L;
        return BIDI_N;
    }
    int lo = 0, hi = BIDI_N_BEREICHE - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (c < BIDI_TAB[m].a) hi = m - 1;
        else if (c > BIDI_TAB[m].b) lo = m + 1;
        else return BIDI_TAB[m].k;
    }
    return BIDI_L;
}

int bidi_ist_rtl_cp(uint32_t c) { if (c < 0x590) return 0; int k = bidi_klasse(c); return k == BIDI_R || k == BIDI_AL; }

/* Erstes starkes Zeichen in t[start..start+len): BIDI_L, BIDI_R (auch AL), sonst BIDI_EN (nur Zahlen) oder BIDI_N */
int bidi_stark(const char* t, int start, int len, int* hat_al) {
    int zahl = 0; if (hat_al) *hat_al = 0;
    for (int i = 0; i < len; ) {
        uint32_t c; int l = utf8_lesen(t, start + i, start + len, &c); i += l;
        int k = bidi_klasse(c);
        if (k == BIDI_L) return BIDI_L;
        if (k == BIDI_R || k == BIDI_AL) { if (hat_al && k == BIDI_AL) *hat_al = 1; return BIDI_R; }
        if (k == BIDI_EN || k == BIDI_AN) zahl = 1;
    }
    return zahl ? BIDI_EN : BIDI_N;
}

int bidi_hat_rtl(const char* t, int start, int len) {
    for (int i = 0; i < len; ) {
        unsigned char b = (unsigned char)t[start + i];
        if (b < 0xD6) { i++; continue; }               /* U+0590 beginnt mit 0xD6 */
        uint32_t c; int l = utf8_lesen(t, start + i, start + len, &c); i += l;
        if (bidi_ist_rtl_cp(c)) return 1;
    }
    return 0;
}

uint32_t bidi_spiegel(uint32_t c) {
    static const uint16_t P[][2] = {
        { '(', ')' }, { '[', ']' }, { '{', '}' }, { '<', '>' }, { 0xAB, 0xBB }, { 0x2039, 0x203A }, { 0x2045, 0x2046 }, { 0x207D, 0x207E },
        { 0x208D, 0x208E }, { 0x2264, 0x2265 }, { 0x2208, 0x220B }, { 0x2282, 0x2283 }, { 0x2286, 0x2287 }, { 0x3008, 0x3009 },
        { 0x300A, 0x300B }, { 0x300C, 0x300D }, { 0x300E, 0x300F }, { 0x3010, 0x3011 }, { 0x3014, 0x3015 }, { 0xFF08, 0xFF09 },
        { 0xFF3B, 0xFF3D }, { 0xFF5B, 0xFF5D }, { 0x2768, 0x2769 }, { 0x276A, 0x276B }, { 0x276C, 0x276D }, { 0x276E, 0x276F },
        { 0x27E8, 0x27E9 }, { 0x29FC, 0x29FD }, { 0x2E28, 0x2E29 }, { 0, 0 } };
    for (int i = 0; P[i][0]; i++) { if (c == P[i][0]) return P[i][1]; if (c == P[i][1]) return P[i][0]; }
    return c;
}

/* ─── Arabisch ─── */
static int arab_idx(uint32_t c) {
    if (c < 0x600 || c > 0x6FF) return -1;
    int lo = 0, hi = ARAB_N - 1;
    while (lo <= hi) { int m = (lo + hi) / 2; if (c < ARAB_FORM[m].c) hi = m - 1; else if (c > ARAB_FORM[m].c) lo = m + 1; else return m; }
    return -1;
}
static int verbindet_links(uint32_t c) {      /* kann sich mit dem FOLGENDEN Zeichen verbinden (hat Anfangs-/Mittelform) */
    if (c == 0x640 || c == 0x200D) return 1;
    int i = arab_idx(c); return i >= 0 && ARAB_FORM[i].f[2] != 0;
}
static int verbindet_rechts(uint32_t c) {     /* kann sich mit dem VORIGEN Zeichen verbinden (hat End-/Mittelform) */
    if (c == 0x640 || c == 0x200D) return 1;
    int i = arab_idx(c); return i >= 0 && ARAB_FORM[i].f[1] != 0;
}
static int durchsichtig(uint32_t c) { return c >= 0x300 && bidi_klasse(c) == BIDI_NSM; }

int arab_braucht_formung(uint32_t c) { return (c >= 0x600 && c <= 0x6FF) || c == 0x200D; }

uint32_t arab_form(const char* t, int i, uint32_t c, int* lamalef_l) {
    *lamalef_l = 0;
    int ai = arab_idx(c);
    if (ai < 0) return c;
    /* voriges und naechstes nicht durchsichtiges Zeichen */
    uint32_t vor = 0, nach = 0; int nach_pos = -1, nach_l = 0;
    for (int j = i; j > 0; ) {
        j = utf8_zurueck(t, j);
        uint32_t p; utf8_lesen(t, j, -1, &p);
        if (!durchsichtig(p)) { vor = p; break; }
    }
    { uint32_t x; int l = utf8_lesen(t, i, -1, &x); int j = i + l;
      while (t[j]) { uint32_t q; int lq = utf8_lesen(t, j, -1, &q); if (!durchsichtig(q)) { nach = q; nach_pos = j; nach_l = lq; break; } j += lq; } }
    int jv = vor && verbindet_links(vor);
    if (c == 0x644 && (nach == 0x622 || nach == 0x623 || nach == 0x625 || nach == 0x627)) {      /* Lam-Alef-Ligatur */
        for (int k = 0; k < 4; k++) if (ARAB_LAMALEF[k].alef == nach) {
            uint32_t f = ARAB_LAMALEF[k].f[jv ? 1 : 0];
            if (f) { *lamalef_l = (nach_pos - i) + nach_l; return f; }
        }
    }
    int jn = nach && ARAB_FORM[ai].f[2] && verbindet_rechts(nach);
    int jr = jv && ARAB_FORM[ai].f[1];
    uint32_t f = jr && jn ? ARAB_FORM[ai].f[3] : jr ? ARAB_FORM[ai].f[1] : jn ? ARAB_FORM[ai].f[2] : ARAB_FORM[ai].f[0];
    return f ? f : c;
}
