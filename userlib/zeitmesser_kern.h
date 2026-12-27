/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * zeitmesser_kern.h - Rechenteil von userprog/zeitmesser.c (Weltuhr, Dauer lesen), ohne Systemaufrufe, am Rechner
 * pruefbar (tools/zeitmesser_test.c).
 *
 * Sommerzeit (Stand der Regeln: 2026, fest einprogrammiert - aendert ein Land sie, stimmt die Weltuhr dort erst
 * nach einem Update):
 *   EU  letzter Sonntag im Maerz bis letzter Sonntag im Oktober, je 01:00 UTC
 *   US  2. Sonntag im Maerz 02:00 bis 1. Sonntag im November 02:00 (Ortszeit)
 *   AU  1. Sonntag im Oktober 02:00 bis 1. Sonntag im April 03:00 (Sydney)
 *   NZ  letzter Sonntag im September 02:00 bis 1. Sonntag im April 03:00
 */
#ifndef ZEITMESSER_KERN_H
#define ZEITMESSER_KERN_H
#include <stdint.h>

enum { ZM_KEINE, ZM_EU, ZM_US, ZM_AU, ZM_NZ };
struct zm_ort { const char* name; int versatz; int regel; };   /* versatz: Minuten zu UTC ohne Sommerzeit */

static const struct zm_ort zm_orte[] = {
    { "UTC", 0, ZM_KEINE },               { "London", 0, ZM_EU },
    { "Berlin", 60, ZM_EU },              { "Athen", 120, ZM_EU },
    { "Istanbul", 180, ZM_KEINE },        { "Moskau", 180, ZM_KEINE },
    { "Dubai", 240, ZM_KEINE },           { "Neu-Delhi", 330, ZM_KEINE },
    { "Bangkok", 420, ZM_KEINE },         { "Peking", 480, ZM_KEINE },
    { "Tokio", 540, ZM_KEINE },           { "Sydney", 600, ZM_AU },
    { "Auckland", 720, ZM_NZ },           { "Johannesburg", 120, ZM_KEINE },
    { "Buenos Aires", -180, ZM_KEINE },   { "Sao Paulo", -180, ZM_KEINE },
    { "New York", -300, ZM_US },          { "Chicago", -360, ZM_US },
    { "Denver", -420, ZM_US },            { "Los Angeles", -480, ZM_US },
    { "Honolulu", -600, ZM_KEINE },
};
#define ZM_ORTE ((int)(sizeof(zm_orte) / sizeof(zm_orte[0])))

/* Tage seit 1970-01-01 <-> Datum (H. Hinnant) */
static inline int64_t zm_tage(int j, int m, int t) {
    j -= m <= 2;
    int64_t era = (j >= 0 ? j : j - 399) / 400, yoe = j - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + t - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}
static inline void zm_datum(int64_t z, int* j, int* m, int* t) {
    z += 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    *t = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *j = (int)(yoe + era * 400 + (*m <= 2));
}
static inline int zm_wochentag(int64_t tage) { return (int)((tage % 7 + 11) % 7); }   /* 0 = Sonntag */

/* n-ter Sonntag (n >= 1) bzw. letzter (n = 0) eines Monats mit 30/31 Tagen, als Tagesnummer */
static inline int64_t zm_sonntag(int j, int m, int n) {
    if (n) { int64_t e = zm_tage(j, m, 1); return e + (7 - zm_wochentag(e)) % 7 + 7 * (n - 1); }
    int64_t l = zm_tage(j, m, (m == 4 || m == 6 || m == 9 || m == 11) ? 30 : 31);
    return l - zm_wochentag(l);
}

/* Versatz in Minuten zum Zeitpunkt utc (Sekunden seit 1970) */
static inline int zm_versatz(const struct zm_ort* o, int64_t utc) {
    int j, m, t; zm_datum(utc / 86400, &j, &m, &t);
    int v = o->versatz; int64_t a, b, std = (int64_t)v * 60;
    switch (o->regel) {
    case ZM_EU: a = zm_sonntag(j, 3, 0) * 86400 + 3600; b = zm_sonntag(j, 10, 0) * 86400 + 3600;
                return utc >= a && utc < b ? v + 60 : v;
    case ZM_US: a = zm_sonntag(j, 3, 2) * 86400 + 7200 - std; b = zm_sonntag(j, 11, 1) * 86400 + 7200 - std - 3600;
                return utc >= a && utc < b ? v + 60 : v;
    case ZM_AU: case ZM_NZ:
                a = (o->regel == ZM_AU ? zm_sonntag(j, 10, 1) : zm_sonntag(j, 9, 0)) * 86400 + 7200 - std;
                b = zm_sonntag(j, 4, 1) * 86400 + 10800 - std - 3600;
                return utc >= a || utc < b ? v + 60 : v;
    default:    return v;
    }
}

/* "5" = 5 Minuten, "2:30" = Minuten:Sekunden, "1:00:00" = Stunden:Minuten:Sekunden. Rueckgabe: Sekunden, 0 = ungueltig */
static inline long zm_dauer(const char* s) {
    long teil[3] = { 0, 0, 0 }; int n = 0, ziffern = 0;
    for (;; s++) {
        if (*s >= '0' && *s <= '9') { teil[n] = teil[n] * 10 + (*s - '0'); if (++ziffern > 4) return 0; }
        else if (*s == ':' && ziffern && n < 2) { n++; ziffern = 0; }
        else if (!*s && ziffern) break;
        else return 0;
    }
    long r = n == 0 ? teil[0] * 60 : n == 1 ? teil[0] * 60 + teil[1] : teil[0] * 3600 + teil[1] * 60 + teil[2];
    if ((n >= 1 && teil[n] > 59) || (n == 2 && teil[1] > 59)) return 0;
    return r > 0 && r <= 99L * 3600 ? r : 0;
}

/* "7:05" / "07:05" -> Minuten seit Mitternacht, -1 = ungueltig */
static inline int zm_uhrzeit(const char* s) {
    int h = 0, m = 0, n = 0;
    while (*s >= '0' && *s <= '9' && n < 2) { h = h * 10 + (*s++ - '0'); n++; }
    if (!n || *s++ != ':') return -1;
    for (n = 0; *s >= '0' && *s <= '9' && n < 2; n++) m = m * 10 + (*s++ - '0');
    return n == 2 && !*s && h < 24 && m < 60 ? h * 60 + m : -1;
}
#endif
