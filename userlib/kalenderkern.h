/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * kalenderkern.h — Datumsrechnung und Termindatei fuer den Kalender.
 * Reine Rechenfunktionen ohne System-Aufrufe, damit sie am PC getestet werden koennen
 * (siehe tools/kalender_test.c).
 *
 * Wochentag: 0 = Montag ... 6 = Sonntag.  Gueltig fuer den gregorianischen Kalender (ab 1583).
 * Feiertage: nur die bundesweit einheitlichen gesetzlichen Feiertage (keine Laender-Feiertage).
 */
#ifndef KALENDERKERN_H
#define KALENDERKERN_H

#include <stdint.h>

#define KAL_JAHR_MIN 1900
#define KAL_JAHR_MAX 2200

static inline int kal_schaltjahr(int j) { return (j % 4 == 0 && j % 100 != 0) || j % 400 == 0; }

static inline int kal_monatstage(int j, int m) {
    static const uint8_t t[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    return (m == 2 && kal_schaltjahr(j)) ? 29 : t[m - 1];
}

/* 0 = Montag ... 6 = Sonntag (Verfahren nach Sakamoto) */
static inline int kal_wochentag(int j, int m, int d) {
    static const uint8_t t[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 3) j--;
    int w = (j + j / 4 - j / 100 + j / 400 + t[m - 1] + d) % 7;   /* 0 = Sonntag */
    return (w + 6) % 7;
}

/* Tag im Jahr, 1..366 */
static inline int kal_jahrestag(int j, int m, int d) {
    int n = d;
    for (int i = 1; i < m; i++) n += kal_monatstage(j, i);
    return n;
}

/* Tage zum Datum addieren (n darf negativ sein) */
static inline void kal_addiere(int* j, int* m, int* d, int n) {
    while (n > 0) {
        int rest = kal_monatstage(*j, *m) - *d;
        if (n <= rest) { *d += n; return; }
        n -= rest + 1; *d = 1;
        if (++*m > 12) { *m = 1; ++*j; }
    }
    while (n < 0) {
        if (-n < *d) { *d += n; return; }
        n += *d;
        if (--*m < 1) { *m = 12; --*j; }
        *d = kal_monatstage(*j, *m);
    }
}

/* Tage zwischen zwei Daten (b - a); nur fuer Jahre >= 1583 sinnvoll */
static inline long kal_tagnummer(int j, int m, int d) {
    long y = j - 1;
    return y * 365 + y / 4 - y / 100 + y / 400 + kal_jahrestag(j, m, d);
}

/* Kalenderwoche nach ISO 8601 (1..53); *kw_jahr = zugehoeriges Wochenjahr */
static inline int kal_kw(int j, int m, int d, int* kw_jahr) {
    int wt = kal_wochentag(j, m, d);                 /* 0 = Montag */
    int tag = kal_jahrestag(j, m, d);
    int kw = (tag - wt + 9) / 7;                     /* (Tag - Wochentag(1..7) + 10) / 7 */
    int jahr = j;
    if (kw < 1) {
        jahr = j - 1;
        /* der 28.12. liegt immer in der letzten Kalenderwoche seines Jahres */
        kw = (kal_jahrestag(jahr, 12, 28) - kal_wochentag(jahr, 12, 28) + 9) / 7;
    } else if (kw == 53) {
        int wt1 = kal_wochentag(j, 1, 1);            /* KW 53 gibt es nur, wenn der 1.1. ein Do ist (oder Mi im Schaltjahr) */
        int hat53 = (wt1 == 3) || (kal_schaltjahr(j) && wt1 == 2);
        if (!hat53) { kw = 1; jahr = j + 1; }
    }
    if (kw_jahr) *kw_jahr = jahr;
    return kw;
}

/* Ostersonntag (Gauss, gregorianisch) */
static inline void kal_ostern(int j, int* m, int* d) {
    int a = j % 19, b = j / 100, c = j % 100, dd = b / 4, e = b % 4, f = (b + 8) / 25;
    int g = (b - f + 1) / 3, h = (19 * a + b - dd - g + 15) % 30, i = c / 4, k = c % 4;
    int l = (32 + 2 * e + 2 * i - h - k) % 7, mm = (a + 11 * h + 22 * l) / 451;
    *m = (h + l - 7 * mm + 114) / 31;
    *d = (h + l - 7 * mm + 114) % 31 + 1;
}

/* Name eines bundesweiten Feiertags (ASCII), sonst 0. */
static inline const char* kal_feiertag(int j, int m, int d) {
    if (m == 1 && d == 1) return "Neujahr";
    if (m == 5 && d == 1) return "Tag der Arbeit";
    if (m == 10 && d == 3) return "Tag der Deutschen Einheit";
    if (m == 12 && d == 25) return "1. Weihnachtstag";
    if (m == 12 && d == 26) return "2. Weihnachtstag";
    int om, od; kal_ostern(j, &om, &od);
    long diff = kal_tagnummer(j, m, d) - kal_tagnummer(j, om, od);
    if (diff == -2) return "Karfreitag";
    if (diff == 0)  return "Ostersonntag";
    if (diff == 1)  return "Ostermontag";
    if (diff == 39) return "Christi Himmelfahrt";
    if (diff == 49) return "Pfingstsonntag";
    if (diff == 50) return "Pfingstmontag";
    return 0;
}

/* ═══ Termine ═══
 * Datei: eine Zeile je Termin  "JJJJ-MM-TT Text".  JJJJ = 0000 bedeutet "jedes Jahr" (Geburtstag usw.).
 * Alles ASCII-/Bytetext, Zeilenende LF (CR wird beim Lesen ignoriert). */
#define KAL_MAX_TERMINE 400
#define KAL_TEXT_LEN    60

typedef struct {
    int16_t jahr;                 /* 0 = jaehrlich */
    uint8_t monat, tag;
    char    text[KAL_TEXT_LEN + 1];
} kal_termin_t;

/* 1 = Termin faellt auf dieses Datum */
static inline int kal_trifft(const kal_termin_t* t, int j, int m, int d) {
    return t->monat == m && t->tag == d && (t->jahr == 0 || t->jahr == j);
}

static inline int kal_zahl(const char* s, int stellen) {
    int v = 0;
    for (int i = 0; i < stellen; i++) { if (s[i] < '0' || s[i] > '9') return -1; v = v * 10 + (s[i] - '0'); }
    return v;
}

/* Eine Zeile (nicht nullterminiert noetig: len) lesen. 0 = ok, -1 = ungueltig */
static inline int kal_zeile_lesen(const char* z, int len, kal_termin_t* t) {
    if (len < 12 || z[4] != '-' || z[7] != '-' || z[10] != ' ') return -1;
    int j = kal_zahl(z, 4), m = kal_zahl(z + 5, 2), d = kal_zahl(z + 8, 2);
    if (j < 0 || m < 1 || m > 12 || d < 1) return -1;
    if (j != 0 && (j < KAL_JAHR_MIN || j > KAL_JAHR_MAX)) return -1;
    if (d > kal_monatstage(j ? j : 2000, m)) return -1;           /* jaehrlich: 29.2. erlaubt */
    int n = 0;
    for (int i = 11; i < len && n < KAL_TEXT_LEN; i++) {
        unsigned char c = (unsigned char)z[i];
        if (c < 32 || c == 127) continue;
        t->text[n++] = (char)c;
    }
    t->text[n] = 0;
    if (n == 0) return -1;
    t->jahr = (int16_t)j; t->monat = (uint8_t)m; t->tag = (uint8_t)d;
    return 0;
}

/* Zeile schreiben (mit LF). Rueckgabe: Laenge */
static inline int kal_zeile_schreiben(const kal_termin_t* t, char* o) {
    int p = 0, j = t->jahr;
    o[p++] = (char)('0' + j / 1000 % 10); o[p++] = (char)('0' + j / 100 % 10);
    o[p++] = (char)('0' + j / 10 % 10);   o[p++] = (char)('0' + j % 10);
    o[p++] = '-'; o[p++] = (char)('0' + t->monat / 10); o[p++] = (char)('0' + t->monat % 10);
    o[p++] = '-'; o[p++] = (char)('0' + t->tag / 10);   o[p++] = (char)('0' + t->tag % 10);
    o[p++] = ' ';
    for (int i = 0; t->text[i]; i++) o[p++] = t->text[i];
    o[p++] = '\n';
    return p;
}

/* "TT.MM.JJJJ" (auch "T.M.JJJJ", "TT.MM." nimmt aktuelles Jahr, siehe aktuell) -> 0 = ok */
static inline int kal_datum_lesen(const char* s, int aktuell, int* j, int* m, int* d) {
    int w[3] = { 0, 0, 0 }, n[3] = { 0, 0, 0 }, f = 0;
    for (int i = 0; s[i]; i++) {
        if (s[i] == '.') { if (++f > 2) return -1; continue; }
        if (s[i] < '0' || s[i] > '9' || n[f] >= 4) return -1;
        w[f] = w[f] * 10 + (s[i] - '0'); n[f]++;
    }
    if (f < 1 || !n[0] || !n[1]) return -1;
    int jj = n[2] ? w[2] : aktuell;
    if (n[2] == 2) jj += 2000;
    if (jj < KAL_JAHR_MIN || jj > KAL_JAHR_MAX || w[1] < 1 || w[1] > 12 || w[0] < 1 || w[0] > kal_monatstage(jj, w[1])) return -1;
    *j = jj; *m = w[1]; *d = w[0];
    return 0;
}

#endif
