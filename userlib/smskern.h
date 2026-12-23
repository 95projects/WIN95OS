/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * smskern.h — SMS-Berechnung ohne Hardware (PDU-Modus), gleicher Code im Programm Telefon
 * und im Hosttest (tools/smskern_test.c).
 *
 * Eigene Umsetzung nach oeffentlichen Spezifikationen:
 *   - 3GPP TS 23.040 (SMS-DELIVER / SMS-SUBMIT, Adressfelder, Zeitstempel, User-Data-Header)
 *   - 3GPP TS 23.038 (GSM-7-Bit-Alphabet mit Erweiterungstabelle, UCS-2, Datenkodierung DCS)
 *
 * Bewusste Grenzen (dokumentiert):
 *   - Gesendet wird GSM-7 oder UCS-2 (UTF-16BE); 8-Bit-Binaernachrichten werden nur als
 *     "binaer" erkannt, nicht dargestellt. Keine Gueltigkeitsdauer (VP), keine Statusberichte.
 *   - Verkettete SMS: Kennung 8 Bit beim Senden (IEI 0x00); beim Empfangen 8 und 16 Bit (IEI 0x00/0x08).
 *   - Sprachspezifische Einzel-/Mehrfachtabellen (National Language Shift) gibt es nicht.
 *   - Texte sind UTF-8. Unbekannte Zeichen beim Empfang werden zu '?'.
 *   - Nicht an echten Netzen geprueft; Pruefwerte stammen aus einer unabhaengigen Python-Umsetzung.
 */
#ifndef SMSKERN_H
#define SMSKERN_H

#include <stdint.h>

#define SK_TEILE_MAX   10
#define SK_TEXT_MAX    1400     /* Bytes UTF-8 einer ganzen Nachricht (Eingabe) */
#define SK_TEIL_TEXT   560      /* UTF-8-Bytes eines empfangenen Teils */

/* ───────── UTF-8 ───────── */

/* Dekodiert UTF-8 nach Code Points. Rueckgabe: Anzahl oder -1 (ungueltig) / -2 (zu lang). */
static inline int sk_utf8_dek(const char* s, uint32_t* cp, int max) {
    int n = 0;
    const uint8_t* p = (const uint8_t*)s;
    while (*p) {
        uint32_t c = *p++;
        int extra = 0;
        if (c < 0x80) extra = 0;
        else if ((c & 0xE0) == 0xC0) { c &= 0x1F; extra = 1; }
        else if ((c & 0xF0) == 0xE0) { c &= 0x0F; extra = 2; }
        else if ((c & 0xF8) == 0xF0) { c &= 0x07; extra = 3; }
        else return -1;
        for (int i = 0; i < extra; i++) {
            if ((*p & 0xC0) != 0x80) return -1;
            c = (c << 6) | (*p++ & 0x3F);
        }
        if ((extra == 1 && c < 0x80) || (extra == 2 && c < 0x800) || (extra == 3 && c < 0x10000) ||
            c > 0x10FFFF || (c >= 0xD800 && c < 0xE000)) return -1;
        if (n >= max) return -2;
        cp[n++] = c;
    }
    return n;
}

/* Haengt einen Code Point als UTF-8 an (o = Schreibposition, max = Puffergroesse inkl. 0). Rueckgabe neue Position. */
static inline int sk_utf8_an(char* out, int o, int max, uint32_t c) {
    uint8_t b[4]; int k = 0;
    if (c < 0x80) b[k++] = (uint8_t)c;
    else if (c < 0x800) { b[k++] = (uint8_t)(0xC0 | (c >> 6)); b[k++] = (uint8_t)(0x80 | (c & 0x3F)); }
    else if (c < 0x10000) { b[k++] = (uint8_t)(0xE0 | (c >> 12)); b[k++] = (uint8_t)(0x80 | ((c >> 6) & 0x3F)); b[k++] = (uint8_t)(0x80 | (c & 0x3F)); }
    else { b[k++] = (uint8_t)(0xF0 | (c >> 18)); b[k++] = (uint8_t)(0x80 | ((c >> 12) & 0x3F)); b[k++] = (uint8_t)(0x80 | ((c >> 6) & 0x3F)); b[k++] = (uint8_t)(0x80 | (c & 0x3F)); }
    if (o + k >= max) return o;
    for (int i = 0; i < k; i++) out[o++] = (char)b[i];
    out[o] = 0;
    return o;
}

/* ───────── GSM-7-Bit-Alphabet (TS 23.038, Standardtabelle) ───────── */

static const uint16_t sk_gsm7_tab[128] = {
    0x0040, 0x00A3, 0x0024, 0x00A5, 0x00E8, 0x00E9, 0x00F9, 0x00EC, 0x00F2, 0x00C7, 0x000A, 0x00D8, 0x00F8, 0x000D, 0x00C5, 0x00E5,
    0x0394, 0x005F, 0x03A6, 0x0393, 0x039B, 0x03A9, 0x03A0, 0x03A8, 0x03A3, 0x0398, 0x039E, 0x0000, 0x00C6, 0x00E6, 0x00DF, 0x00C9,
    0x0020, 0x0021, 0x0022, 0x0023, 0x00A4, 0x0025, 0x0026, 0x0027, 0x0028, 0x0029, 0x002A, 0x002B, 0x002C, 0x002D, 0x002E, 0x002F,
    0x0030, 0x0031, 0x0032, 0x0033, 0x0034, 0x0035, 0x0036, 0x0037, 0x0038, 0x0039, 0x003A, 0x003B, 0x003C, 0x003D, 0x003E, 0x003F,
    0x00A1, 0x0041, 0x0042, 0x0043, 0x0044, 0x0045, 0x0046, 0x0047, 0x0048, 0x0049, 0x004A, 0x004B, 0x004C, 0x004D, 0x004E, 0x004F,
    0x0050, 0x0051, 0x0052, 0x0053, 0x0054, 0x0055, 0x0056, 0x0057, 0x0058, 0x0059, 0x005A, 0x00C4, 0x00D6, 0x00D1, 0x00DC, 0x00A7,
    0x00BF, 0x0061, 0x0062, 0x0063, 0x0064, 0x0065, 0x0066, 0x0067, 0x0068, 0x0069, 0x006A, 0x006B, 0x006C, 0x006D, 0x006E, 0x006F,
    0x0070, 0x0071, 0x0072, 0x0073, 0x0074, 0x0075, 0x0076, 0x0077, 0x0078, 0x0079, 0x007A, 0x00E4, 0x00F6, 0x00F1, 0x00FC, 0x00E0,
};
/* Erweiterungstabelle (nach ESC 0x1B): Code -> Code Point */
static inline uint32_t sk_gsm7_ext_cp(uint8_t code) {
    switch (code) {
    case 0x0A: return 0x0C;   case 0x14: return '^';  case 0x28: return '{';  case 0x29: return '}';
    case 0x2F: return '\\';   case 0x3C: return '[';  case 0x3D: return '~';  case 0x3E: return ']';
    case 0x40: return '|';    case 0x65: return 0x20AC;
    default: return 0;
    }
}
static inline int sk_gsm7_ext_code(uint32_t cp) {
    switch (cp) {
    case 0x0C: return 0x0A;   case '^': return 0x14;  case '{': return 0x28;  case '}': return 0x29;
    case '\\': return 0x2F;   case '[': return 0x3C;  case '~': return 0x3D;  case ']': return 0x3E;
    case '|': return 0x40;    case 0x20AC: return 0x65;
    default: return -1;
    }
}

/* Code Point -> GSM-7. out[0..1]; Rueckgabe: 0 nicht darstellbar, 1 ein Septett, 2 Escape + Code */
static inline int sk_gsm7_zeichen(uint32_t cp, uint8_t* out) {
    for (int i = 0; i < 128; i++) if (i != 0x1B && sk_gsm7_tab[i] == cp) { out[0] = (uint8_t)i; return 1; }
    int e = sk_gsm7_ext_code(cp);
    if (e >= 0) { out[0] = 0x1B; out[1] = (uint8_t)e; return 2; }
    return 0;
}

/* Alle Zeichen GSM-7-tauglich? Septette in *sept (inkl. Escapes). */
static inline int sk_ist_gsm7(const uint32_t* cp, int n, int* sept) {
    int s = 0; uint8_t t[2];
    for (int i = 0; i < n; i++) { int k = sk_gsm7_zeichen(cp[i], t); if (!k) return 0; s += k; }
    if (sept) *sept = s;
    return 1;
}

/* ───────── Bit-Packen ───────── */

/* Septette ab Bit startbit in out packen (out muss vorher genullt sein). */
static inline void sk_pack7(const uint8_t* sept, int n, int startbit, uint8_t* out) {
    int bit = startbit;
    for (int i = 0; i < n; i++) {
        for (int b = 0; b < 7; b++, bit++)
            if ((sept[i] >> b) & 1) out[bit >> 3] |= (uint8_t)(1u << (bit & 7));
    }
}
static inline uint8_t sk_lies7(const uint8_t* d, int dn, int bit) {
    uint8_t v = 0;
    for (int b = 0; b < 7; b++, bit++) {
        int by = bit >> 3;
        if (by < dn && ((d[by] >> (bit & 7)) & 1)) v |= (uint8_t)(1u << b);
    }
    return v;
}

/* ───────── Rufnummern ───────── */

/* Normiert eine eingegebene Nummer: Ziffern, fuehrendes '+'; Leerzeichen - / ( ) . werden entfernt, "00" am Anfang -> '+'.
 * Rueckgabe: Laenge der Nummer in out, 0 = ungueltig (leer, falsche Zeichen, zu lang). out mindestens 24 Byte. */
static inline int sk_nummer_normieren(const char* in, char* out) {
    int o = 0; int ziffern = 0;
    for (int i = 0; in[i]; i++) {
        char c = in[i];
        if (c == ' ' || c == '-' || c == '/' || c == '(' || c == ')' || c == '.') continue;
        if (c == '+' && o == 0) { out[o++] = '+'; continue; }
        if (c < '0' || c > '9') { out[0] = 0; return 0; }
        if (ziffern >= 20) { out[0] = 0; return 0; }
        out[o++] = c; ziffern++;
    }
    out[o] = 0;
    if (ziffern == 0) { out[0] = 0; return 0; }
    if (o >= 3 && out[0] == '0' && out[1] == '0') {   /* 00 49 ... -> +49 ... */
        for (int i = 2; i <= o; i++) out[i - 1] = out[i];
        out[0] = '+'; o--;
        if (o - 1 < 1) { out[0] = 0; return 0; }
    }
    return o;
}

/* ───────── Senden: SMS-SUBMIT bauen ───────── */

struct sk_teil {
    uint8_t tpdu[176];
    int     tpdu_len;       /* Laenge ohne SMSC-Angabe (der Wert fuer AT+CMGS=<len>) */
    char    hex[360];       /* "00" (SMSC des Moduls) + TPDU in Hex, Grossbuchstaben */
};

static inline void sk_hexen(const uint8_t* d, int n, char* out) {
    static const char H[] = "0123456789ABCDEF";
    for (int i = 0; i < n; i++) { out[2 * i] = H[d[i] >> 4]; out[2 * i + 1] = H[d[i] & 15]; }
    out[2 * n] = 0;
}

/* Rueckgabe: Alphabet (0 GSM-7, 2 UCS-2) im Bit 0..1 nicht noetig; hier zaehlt nur *ucs2.
 * Zaehlt eine Nachricht: Zeichen (Code Points), Teile, UCS-2 ja/nein. Rueckgabe 0 ok, <0 Fehler (UTF-8 ungueltig/zu lang). */
static inline int sk_zaehlen(const char* utf8, int* zeichen, int* teile, int* ucs2) {
    static uint32_t cp[SK_TEXT_MAX];
    int n = sk_utf8_dek(utf8, cp, SK_TEXT_MAX);
    if (n < 0) return n;
    int s = 0;
    if (sk_ist_gsm7(cp, n, &s)) {
        if (ucs2) *ucs2 = 0;
        /* Teile mit Escape-Paaren, die nicht getrennt werden */
        int t = 0;
        if (s <= 160) t = (n == 0) ? 0 : 1;
        else {
            int cur = 0; t = 1; uint8_t tmp[2];
            for (int i = 0; i < n; i++) { int k = sk_gsm7_zeichen(cp[i], tmp); if (cur + k > 153) { t++; cur = 0; } cur += k; }
        }
        if (zeichen) *zeichen = n;
        if (teile) *teile = t;
    } else {
        if (ucs2) *ucs2 = 1;
        int u = 0; for (int i = 0; i < n; i++) u += cp[i] >= 0x10000 ? 2 : 1;
        int t;
        if (u <= 70) t = 1;
        else {
            int cur = 0; t = 1;
            for (int i = 0; i < n; i++) { int k = cp[i] >= 0x10000 ? 2 : 1; if (cur + k > 67) { t++; cur = 0; } cur += k; }
        }
        if (zeichen) *zeichen = n;
        if (teile) *teile = t;
    }
    return 0;
}

/* Baut die SMS-SUBMIT-PDUs. nummer: normiert (sk_nummer_normieren). ref: Kennung verketteter Nachrichten.
 * Rueckgabe: Anzahl Teile (>=1), -1 Nummer/Text ungueltig, -2 zu lang (mehr als max_teile), -3 leerer Text. */
static inline int sk_senden_bauen(const char* nummer, const char* utf8, int ref, struct sk_teil* teile, int max_teile) {
    static uint32_t cp[SK_TEXT_MAX];
    int n = sk_utf8_dek(utf8, cp, SK_TEXT_MAX);
    if (n < 0) return -1;
    if (n == 0) return -3;
    /* Adresse */
    int intl = nummer[0] == '+';
    const char* dz = nummer + (intl ? 1 : 0);
    int dn = 0; while (dz[dn]) { if (dz[dn] < '0' || dz[dn] > '9') return -1; dn++; }
    if (dn < 1 || dn > 20) return -1;

    int gsm = 0, sept = 0;
    gsm = sk_ist_gsm7(cp, n, &sept);
    int einzel_max = gsm ? 160 : 70, teil_max = gsm ? 153 : 67;
    int gesamt = gsm ? sept : 0;
    if (!gsm) { for (int i = 0; i < n; i++) gesamt += cp[i] >= 0x10000 ? 2 : 1; }
    int mehrteilig = gesamt > einzel_max;

    int pos = 0, t = 0;            /* pos = Index in cp */
    while (pos < n) {
        if (t >= max_teile || t >= SK_TEILE_MAX) return -2;
        /* Einheiten fuer diesen Teil waehlen */
        uint8_t sp[170]; int sn = 0;       /* Septette */
        uint8_t u16[150]; int un = 0;      /* UCS-2-Bytes */
        int grenze = mehrteilig ? teil_max : einzel_max;
        if (gsm) {
            while (pos < n) {
                uint8_t c2[2]; int k = sk_gsm7_zeichen(cp[pos], c2);
                if (sn + k > grenze) break;
                for (int j = 0; j < k; j++) sp[sn++] = c2[j];
                pos++;
            }
        } else {
            int units = 0;
            while (pos < n) {
                int k = cp[pos] >= 0x10000 ? 2 : 1;
                if (units + k > grenze) break;
                if (k == 2) {
                    uint32_t v = cp[pos] - 0x10000; uint16_t hi = (uint16_t)(0xD800 + (v >> 10)), lo = (uint16_t)(0xDC00 + (v & 0x3FF));
                    u16[un++] = (uint8_t)(hi >> 8); u16[un++] = (uint8_t)hi; u16[un++] = (uint8_t)(lo >> 8); u16[un++] = (uint8_t)lo;
                } else { u16[un++] = (uint8_t)(cp[pos] >> 8); u16[un++] = (uint8_t)cp[pos]; }
                units += k; pos++;
            }
        }
        struct sk_teil* tt = &teile[t];
        uint8_t* p = tt->tpdu; int o = 0;
        p[o++] = (uint8_t)(0x01 | (mehrteilig ? 0x40 : 0));   /* SMS-SUBMIT, keine Gueltigkeitsdauer, UDHI wenn verkettet */
        p[o++] = 0x00;                                        /* MR: das Modul vergibt sie */
        p[o++] = (uint8_t)dn;                                 /* Laenge in Ziffern */
        p[o++] = intl ? 0x91 : 0x81;                          /* TON/NPI: international / unbekannt, ISDN-Plan */
        for (int i = 0; i < dn; i += 2) {
            uint8_t lo = (uint8_t)(dz[i] - '0'), hi = (i + 1 < dn) ? (uint8_t)(dz[i + 1] - '0') : 0x0F;
            p[o++] = (uint8_t)((hi << 4) | lo);
        }
        p[o++] = 0x00;                                        /* PID */
        p[o++] = gsm ? 0x00 : 0x08;                           /* DCS: GSM-7 / UCS-2 */
        int udl_pos = o++;
        int hdr = 0;
        if (mehrteilig) {
            p[o++] = 0x05; p[o++] = 0x00; p[o++] = 0x03; p[o++] = (uint8_t)ref;
            p[o++] = 0; p[o++] = (uint8_t)(t + 1);            /* Gesamtzahl wird unten nachgetragen */
            hdr = 6;
        }
        if (gsm) {
            int startbit = hdr * 8, fill = 0;
            if (hdr) fill = (7 - (hdr * 8) % 7) % 7;
            startbit += fill;
            int bytes = (startbit + 7 * sn + 7) / 8 - hdr;
            for (int i = 0; i < bytes; i++) p[o + i] = 0;
            /* packen relativ zum Anfang des UD (inkl. Header-Bytes): UD-Zeiger = p + udl_pos + 1 */
            uint8_t* ud = p + udl_pos + 1;
            for (int i = hdr; i < hdr + bytes; i++) ud[i] = 0;
            sk_pack7(sp, sn, startbit, ud);
            p[udl_pos] = (uint8_t)((hdr ? (hdr * 8 + fill) / 7 : 0) + sn);
            o += bytes;
        } else {
            for (int i = 0; i < un; i++) p[o++] = u16[i];
            p[udl_pos] = (uint8_t)(hdr + un);
        }
        tt->tpdu_len = o;
        t++;
    }
    if (mehrteilig) {
        for (int i = 0; i < t; i++) {
            /* Gesamtzahl im Header: tpdu[udl_pos+1 + 4] */
            struct sk_teil* tt = &teile[i];
            int dn2 = dn; int o = 4 + (dn2 + 1) / 2 + 2 + 1;      /* Position von UDL+1 */
            tt->tpdu[o + 4] = (uint8_t)t;
        }
    }
    for (int i = 0; i < t; i++) {
        teile[i].hex[0] = '0'; teile[i].hex[1] = '0';
        sk_hexen(teile[i].tpdu, teile[i].tpdu_len, teile[i].hex + 2);
    }
    return t;
}

/* ───────── Empfangen: SMS-DELIVER lesen ───────── */

struct sk_nachricht {
    int  art;                    /* 0 SMS-DELIVER, 1 SMS-SUBMIT (gespeicherte gesendete), 2 Statusbericht, -1 unbekannt */
    char nummer[24];             /* Absender (Ziffern, '+' bei international, Text bei alphanumerisch) */
    int  alphanumerisch;
    char text[SK_TEIL_TEXT];     /* UTF-8 */
    int  binaer;                 /* 8-Bit-Daten: kein Text */
    int  jahr, mon, tag, std, min, sek;   /* Zeitstempel des Dienstzentrums (Ortszeit des Netzes); 0 = fehlt */
    int  tz_viertel;             /* Zeitzone in Viertelstunden gegenueber UTC */
    int  ucs2;
    int  verkettet;              /* 1 = Teil einer verketteten Nachricht */
    int  ref, gesamt, teil;      /* Kennung, Anzahl Teile, Nummer dieses Teils (ab 1) */
};

static inline int sk_hexwert(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}
static inline int sk_hex_dek(const char* h, uint8_t* out, int max) {
    int n = 0;
    while (h[0] && h[1]) {
        int a = sk_hexwert(h[0]), b = sk_hexwert(h[1]);
        if (a < 0 || b < 0 || n >= max) return -1;
        out[n++] = (uint8_t)((a << 4) | b); h += 2;
    }
    if (h[0]) return -1;
    return n;
}
static inline int sk_bcd2(uint8_t b) { return (b & 15) * 10 + (b >> 4); }

/* Liest eine PDU im Hex-Format wie sie AT+CMGL / AT+CMGR liefert (mit SMSC-Angabe vorneweg).
 * Rueckgabe: 0 ok, -1 Hex ungueltig, -2 PDU zu kurz/abgeschnitten, -3 Art nicht unterstuetzt (art gesetzt). */
static inline int sk_deliver_lesen(const char* hex, struct sk_nachricht* m) {
    uint8_t d[200];
    int dn = sk_hex_dek(hex, d, (int)sizeof d);
    if (dn < 0) return -1;
    for (unsigned i = 0; i < sizeof *m; i++) ((uint8_t*)m)[i] = 0;
    m->art = -1;
    int o = 0;
    if (dn < 2) return -2;
    o = 1 + d[0];                       /* SMSC-Angabe ueberspringen */
    if (o >= dn) return -2;
    uint8_t fo = d[o++];
    int mti = fo & 3;
    m->art = mti == 0 ? 0 : mti == 1 ? 1 : mti == 2 ? 2 : -1;
    if (mti != 0) return -3;
    if (o >= dn) return -2;
    int oal = d[o++];                   /* Laenge in Halboktetten */
    if (o >= dn) return -2;
    uint8_t toa = d[o++];
    int obytes = (oal + 1) / 2;
    if (o + obytes > dn) return -2;
    int typ = (toa >> 4) & 7;
    if (typ == 5) {                     /* alphanumerisch: GSM-7 in den Halboktetten */
        int sc = oal * 4 / 7, k = 0;
        for (int i = 0; i < sc && k < 22; i++) {
            uint8_t v = sk_lies7(d + o, obytes, i * 7);
            uint16_t cp = v == 0x1B ? 0 : sk_gsm7_tab[v];
            m->nummer[k++] = (cp >= 0x20 && cp < 0x7F) ? (char)cp : '?';
        }
        m->nummer[k] = 0; m->alphanumerisch = 1;
    } else {
        int k = 0;
        if (typ == 1) m->nummer[k++] = '+';
        for (int i = 0; i < oal && k < 22; i++) {
            uint8_t b = d[o + i / 2]; int v = (i & 1) ? (b >> 4) : (b & 15);
            static const char Z[] = "0123456789*#abc";
            if (v > 14) break;
            m->nummer[k++] = Z[v];
        }
        m->nummer[k] = 0;
    }
    o += obytes;
    if (o + 2 + 7 + 1 > dn) return -2;
    o++;                                /* PID */
    uint8_t dcs = d[o++];
    {   /* Zeitstempel */
        m->jahr = 2000 + sk_bcd2(d[o]); m->mon = sk_bcd2(d[o + 1]); m->tag = sk_bcd2(d[o + 2]);
        m->std = sk_bcd2(d[o + 3]); m->min = sk_bcd2(d[o + 4]); m->sek = sk_bcd2(d[o + 5]);
        uint8_t tz = d[o + 6]; int neg = (tz & 0x08) != 0; tz &= 0xF7;
        int q = (tz & 15) * 10 + (tz >> 4);
        m->tz_viertel = neg ? -q : q;
        o += 7;
    }
    int udl = d[o++];
    /* Datenkodierung */
    int alph = 0;                       /* 0 GSM-7, 1 8-Bit, 2 UCS-2 */
    if ((dcs & 0xC0) == 0x00) alph = (dcs >> 2) & 3;
    else if ((dcs & 0xF0) == 0xE0) alph = 2;
    else if ((dcs & 0xF0) == 0xF0) alph = (dcs & 4) ? 1 : 0;
    else if ((dcs & 0xF0) == 0xC0 || (dcs & 0xF0) == 0xD0) alph = 0;
    if (alph == 3) alph = 0;
    m->ucs2 = alph == 2;
    int udbytes = alph == 0 ? (udl * 7 + 7) / 8 : udl;
    if (o + udbytes > dn) return -2;
    const uint8_t* ud = d + o;
    int hdr = 0;                        /* Bytes des User-Data-Headers inkl. Laengenbyte */
    if (fo & 0x40) {
        if (udbytes < 1) return -2;
        hdr = 1 + ud[0];
        if (hdr > udbytes) return -2;
        int q = 1;
        while (q + 2 <= hdr) {
            int iei = ud[q], il = ud[q + 1];
            if (q + 2 + il > hdr) break;
            if (iei == 0x00 && il == 3) { m->verkettet = 1; m->ref = ud[q + 2]; m->gesamt = ud[q + 3]; m->teil = ud[q + 4]; }
            else if (iei == 0x08 && il == 4) { m->verkettet = 1; m->ref = (ud[q + 2] << 8) | ud[q + 3]; m->gesamt = ud[q + 4]; m->teil = ud[q + 5]; }
            q += 2 + il;
        }
        if (m->verkettet && (m->gesamt < 1 || m->teil < 1 || m->teil > m->gesamt)) m->verkettet = 0;
    }
    int t = 0;
    if (alph == 1) { m->binaer = 1; m->text[0] = 0; return 0; }
    if (alph == 0) {
        int skip = 0, fill = 0;
        if (hdr) { fill = (7 - (hdr * 8) % 7) % 7; skip = (hdr * 8 + fill) / 7; }
        int zeichen = udl - skip;
        if (zeichen < 0) return -2;
        int esc = 0;
        for (int i = 0; i < zeichen; i++) {
            uint8_t v = sk_lies7(ud, udbytes, (skip + i) * 7);
            uint32_t cp;
            if (esc) { cp = sk_gsm7_ext_cp(v); if (!cp) cp = (v < 128 && v != 0x1B) ? sk_gsm7_tab[v] : '?'; esc = 0; }
            else if (v == 0x1B) { esc = 1; continue; }
            else cp = sk_gsm7_tab[v];
            t = sk_utf8_an(m->text, t, SK_TEIL_TEXT, cp);
        }
    } else {
        int b = hdr;
        while (b + 1 < udbytes) {
            uint32_t u = ((uint32_t)ud[b] << 8) | ud[b + 1]; b += 2;
            if (u >= 0xD800 && u < 0xDC00 && b + 1 < udbytes) {
                uint32_t l = ((uint32_t)ud[b] << 8) | ud[b + 1];
                if (l >= 0xDC00 && l < 0xE000) { u = 0x10000 + ((u - 0xD800) << 10) + (l - 0xDC00); b += 2; }
                else u = '?';
            } else if (u >= 0xD800 && u < 0xE000) u = '?';
            t = sk_utf8_an(m->text, t, SK_TEIL_TEXT, u);
        }
    }
    m->text[t] = 0;
    return 0;
}

#endif
