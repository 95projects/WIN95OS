/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef UHR_PROTOKOLL_H
#define UHR_PROTOKOLL_H
/*
 * English: Retro Watch protocol version 1, client side (Win95OS = BLE central).
 * Deutsch: Protokoll der Retro Watch, Version 1, Seite von Win95OS.
 *
 * The only binding specification is docs/protokoll-v1.md in the watch repository https://github.com/95projects/WATCH95OS
 * This header implements it and does not define anything of its own.
 * Die einzige verbindliche Spezifikation ist docs/protokoll-v1.md im Uhr-Repository https://github.com/95projects/WATCH95OS
 * Dieser Kopf setzt sie um und legt nichts Eigenes fest.
 */
#include <stdint.h>

#define UHR_SYNC    0xA5
#define UHR_VERSION 1
enum { UHR_ZEIT_SETZEN = 1, UHR_ZEIT_LESEN = 2, UHR_MELDUNG = 3, UHR_WECKER_SETZEN = 4, UHR_WECKER_LESEN = 5, UHR_STOPPUHR_STATUS = 6 };
#define UHR_ANTWORT 0x80           /* Antwort = Typ | 0x80 */
#define UHR_FEHLERRAHMEN 0xFF      /* Nutzdaten: Typ, Fehlercode */
enum { UHR_F_VERSION = 1, UHR_F_TYP = 2, UHR_F_LAENGE = 3, UHR_F_SUMME = 4, UHR_F_WERT = 5 };
#define UHR_KOPF 4                 /* Sync, Version, Typ, Laenge */
#define UHR_NUTZ_MAX 65            /* Prioritaet + 64 Zeichen */
#define UHR_RAHMEN_MAX (UHR_KOPF + UHR_NUTZ_MAX + 2)
#define UHR_MELDUNG_MAX 64
#define UHR_WECKER_MAX 8
#define UHR_STILLE_MS 500          /* angefangener Rahmen verfaellt nach 0,5 s ohne Byte */

/* UUIDs, 128 bit, in der Byte-Reihenfolge des ATT (little-endian, also die Zeichenkette von hinten gelesen) */
#define UHR_UUID_DIENST      { 0xba,0x0a,0x73,0x9a,0x2d,0x3b,0x5d,0x9d,0x31,0x4c,0xa4,0xd7,0x0e,0xcb,0x19,0x85 }
#define UHR_UUID_SCHREIBEN   { 0x7a,0xeb,0x84,0x48,0xf9,0x09,0x92,0x98,0x41,0x41,0xc8,0x5a,0xcf,0x34,0x0a,0x88 }
#define UHR_UUID_BENACHRICHTIGEN { 0x1e,0xcd,0xf8,0x28,0xbf,0xac,0xc5,0x8e,0xea,0x4e,0x4f,0x64,0x39,0x48,0xcd,0x82 }

static inline uint16_t uhr_crc16(const uint8_t* d, uint32_t n) {
    uint16_t c = 0xFFFF;
    for (uint32_t i = 0; i < n; i++) {
        c ^= (uint16_t)((uint16_t)d[i] << 8);
        for (int b = 0; b < 8; b++) c = (c & 0x8000) ? (uint16_t)((c << 1) ^ 0x1021) : (uint16_t)(c << 1);
    }
    return c;
}

/* Rahmen bauen (out: UHR_RAHMEN_MAX Byte). Rueckgabe: Gesamtlaenge, 0 = Nutzlast zu gross. */
static inline uint32_t uhr_rahmen_bauen(uint8_t* out, uint8_t typ, const uint8_t* nutz, uint32_t n) {
    if (n > UHR_NUTZ_MAX) return 0;
    out[0] = UHR_SYNC; out[1] = UHR_VERSION; out[2] = typ; out[3] = (uint8_t)n;
    for (uint32_t i = 0; i < n; i++) out[UHR_KOPF + i] = nutz[i];
    uint16_t c = uhr_crc16(out + 1, UHR_KOPF - 1 + n);
    out[UHR_KOPF + n] = (uint8_t)c; out[UHR_KOPF + n + 1] = (uint8_t)(c >> 8);
    return UHR_KOPF + n + 2;
}

/* Empfang Byte fuer Byte. 0 = noch nicht fertig, 1 = Rahmen fertig (typ, nutz(e), e->laenge; gueltig bis zum naechsten Byte),
 * -1 = falsche Pruefsumme oder zu lang (verworfen), 2 = Rahmen mit anderer Version. */
struct uhr_empfang { uint8_t puf[UHR_RAHMEN_MAX]; uint32_t n; uint8_t typ; uint8_t version; uint8_t laenge; };
static inline const uint8_t* uhr_nutz(const struct uhr_empfang* e) { return e->puf + UHR_KOPF; }
static inline int uhr_empfang_byte(struct uhr_empfang* e, uint8_t b) {
    if (e->n >= UHR_RAHMEN_MAX) e->n = 0;
    if (e->n == 0 && b != UHR_SYNC) return 0;
    e->puf[e->n++] = b;
    if (e->n < UHR_KOPF) return 0;
    uint32_t pl = e->puf[3];
    if (pl > UHR_NUTZ_MAX) { e->n = 0; return -1; }
    if (e->n < UHR_KOPF + pl + 2) return 0;
    uint16_t soll = (uint16_t)(e->puf[UHR_KOPF + pl] | (e->puf[UHR_KOPF + pl + 1] << 8));
    e->n = 0;
    if (soll != uhr_crc16(e->puf + 1, UHR_KOPF - 1 + pl)) return -1;
    e->version = e->puf[1]; e->typ = e->puf[2]; e->laenge = (uint8_t)pl;
    return e->version != UHR_VERSION ? 2 : 1;
}

/* Zeit (6 Byte): Jahr ab 2000, Monat, Tag, Stunde, Minute, Sekunde - Ortszeit. Aus Sekunden seit 1970 (schon in Ortszeit).
 * 0 = ok, -1 = ausserhalb 2000..2099. (Datumsrechnung nach H. Hinnant, civil_from_days.) */
static inline int uhr_zeit_packen(uint8_t* o, int64_t ortszeit) {
    if (ortszeit < 946684800LL || ortszeit >= 4102444800LL) return -1;
    int64_t z = ortszeit / 86400 + 719468, era = z / 146097, doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153, t = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9, y = yoe + era * 400 + (m <= 2);
    uint32_t r = (uint32_t)(ortszeit % 86400);
    o[0] = (uint8_t)(y - 2000); o[1] = (uint8_t)m; o[2] = (uint8_t)t;
    o[3] = (uint8_t)(r / 3600); o[4] = (uint8_t)(r / 60 % 60); o[5] = (uint8_t)(r % 60);
    return 0;
}

/* UTF-8 -> druckbares ASCII fuer die Segmentanzeige (ae, oe, ue, ss ...; Unbekanntes wird '?').
 * Schreibt hoechstens max Zeichen nach o (o darf 0 sein) und liefert die volle Laenge - so sieht der Aufrufer, was nicht passt. */
static inline int uhr_ascii(const char* s, char* o, int max) {
    /* U+00C0..U+00FF */
    static const char* const latin[64] = {
        "A","A","A","A","Ae","A","AE","C","E","E","E","E","I","I","I","I","D","N","O","O","O","O","Oe","x","O","U","U","U","Ue","Y","Th","ss",
        "a","a","a","a","ae","a","ae","c","e","e","e","e","i","i","i","i","d","n","o","o","o","o","oe","/","o","u","u","u","ue","y","th","y" };
    const uint8_t* p = (const uint8_t*)s;
    int n = 0;
    while (*p) {
        uint32_t c = *p++;
        int mehr = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (mehr) c &= 0x3Fu >> mehr;
        while (mehr-- && (*p & 0xC0) == 0x80) c = (c << 6) | (*p++ & 0x3F);
        char ein[2] = { 0, 0 };
        const char* t = ein;
        if (c >= 0x20 && c <= 0x7E) ein[0] = (char)c;
        else if (c < 0x20 || c == 0xA0) ein[0] = ' ';
        else if (c >= 0xC0 && c <= 0xFF) t = latin[c - 0xC0];
        else if (c == 0x20AC) t = "EUR";
        else if (c == 0x1E9E) t = "SS";
        else if (c == 0x2018 || c == 0x2019 || c == 0x201A) ein[0] = '\'';
        else if (c == 0x201C || c == 0x201D || c == 0x201E || c == 0xAB || c == 0xBB) ein[0] = '"';
        else if (c == 0x2013 || c == 0x2014) ein[0] = '-';
        else if (c == 0x2026) t = "...";
        else if (c == 0xB0) t = "deg";
        else ein[0] = '?';
        for (; *t; t++, n++) if (o && n < max) o[n] = *t;
    }
    return n;
}

/* Anzahl Stuecke fuer eine Rahmenlaenge: je Stueck MTU-3 Byte (Standard-MTU 23 -> 20) */
static inline uint32_t uhr_stuecke(uint32_t rahmen_n, uint32_t mtu) { uint32_t k = mtu > 3 ? mtu - 3 : 1; return (rahmen_n + k - 1) / k; }

#endif
