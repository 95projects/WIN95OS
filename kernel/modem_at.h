/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef MODEM_AT_H
#define MODEM_AT_H
/*
 * Rechenteil der AT-Engine (Dez 2026): Zeilenleser, Klassifizierung der Antworten, Auswertung der Standard-Antworten nach
 * 3GPP TS 27.007 (+CPIN, +CSQ, +CREG, +CEREG, +COPS, +CME ERROR) und 27.005 (+CMS ERROR, +CMTI). Reine Funktionen ohne
 * Kernel-Abhaengigkeit: am PC testbar (tools/modem_at_test.c). Nur nach der Spezifikation geschrieben, nicht an echter
 * Hardware geprueft.
 */
#include <stdint.h>

#define MAT_ZEILE 256

/* Klassen einer empfangenen Zeile */
enum {
    MAT_LEER = 0,        /* leere Zeile */
    MAT_OK,              /* "OK" */
    MAT_ERROR,           /* "ERROR" */
    MAT_CME,             /* "+CME ERROR: n" oder Text (code = n, -1 = Text) */
    MAT_CMS,             /* "+CMS ERROR: n" */
    MAT_NO_CARRIER,
    MAT_BUSY,
    MAT_NO_ANSWER,
    MAT_NO_DIALTONE,
    MAT_RING,            /* unaufgeforderte Meldungen: */
    MAT_CLIP,            /* +CLIP: "nummer",type */
    MAT_CMTI,            /* +CMTI: "SM",index */
    MAT_CREG_URC,        /* +CREG: stat (ohne n) bzw. +CREG: stat,lac,ci */
    MAT_CEREG_URC,
    MAT_ANDERE           /* Daten- oder Informationszeile (zur laufenden Antwort) */
};

struct mat_leser { char z[MAT_ZEILE]; int n; };

static inline void mat_leser_leeren(struct mat_leser* l) { l->n = 0; l->z[0] = 0; }

/* Ein Zeichen einlesen. 1 = eine Zeile ist fertig (steht in l->z, ohne CR/LF; danach mat_leser_leeren aufrufen), sonst 0.
 * Die Eingabeaufforderung "> " (SMS-Text folgt) hat kein Zeilenende: sie gilt als Zeile, sobald "> " dasteht. */
static inline int mat_zeichen(struct mat_leser* l, uint8_t c) {
    if (c == '\r' || c == '\n') {
        if (l->n == 0) return 0;          /* leere Zeilen (CR LF) werden uebersprungen */
        l->z[l->n] = 0; return 1;
    }
    if (l->n < MAT_ZEILE - 1) l->z[l->n++] = (char)c;
    if (l->n == 2 && l->z[0] == '>' && l->z[1] == ' ') { l->z[2] = 0; return 1; }
    return 0;
}

static inline int mat_beginnt(const char* s, const char* p) { while (*p) { if (*s++ != *p++) return 0; } return 1; }
static inline int mat_gleich(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }

/* Zahl ab s lesen (mit optionalem Minus); stellt s hinter die Zahl. Rueckgabe 1 = Zahl gefunden */
static inline int mat_zahl(const char** s, int* v) {
    const char* p = *s; int neg = 0, n = 0, ok = 0;
    while (*p == ' ') p++;
    if (*p == '-') { neg = 1; p++; }
    while (*p >= '0' && *p <= '9') { n = n * 10 + (*p - '0'); p++; ok = 1; }
    if (!ok) return 0;
    *v = neg ? -n : n; *s = p; return 1;
}
static inline void mat_komma(const char** s) { while (**s == ' ') (*s)++; if (**s == ',') (*s)++; }

/* Zeile einordnen. *code: CME/CMS-Fehlernummer (-1 wenn Text statt Nummer). */
static inline int mat_klasse(const char* z, int* code) {
    if (code) *code = 0;
    if (!z[0]) return MAT_LEER;
    if (mat_gleich(z, "OK")) return MAT_OK;
    if (mat_gleich(z, "ERROR")) return MAT_ERROR;
    if (mat_gleich(z, "NO CARRIER")) return MAT_NO_CARRIER;
    if (mat_gleich(z, "BUSY")) return MAT_BUSY;
    if (mat_gleich(z, "NO ANSWER")) return MAT_NO_ANSWER;
    if (mat_gleich(z, "NO DIALTONE")) return MAT_NO_DIALTONE;
    if (mat_gleich(z, "RING")) return MAT_RING;
    if (mat_beginnt(z, "+CME ERROR:") || mat_beginnt(z, "+CMS ERROR:")) {
        int cms = z[2] == 'M' && z[3] == 'S';
        const char* p = z + 11; int v;
        if (code) *code = mat_zahl(&p, &v) ? v : -1;
        return cms ? MAT_CMS : MAT_CME;
    }
    if (mat_beginnt(z, "+CLIP:")) return MAT_CLIP;
    if (mat_beginnt(z, "+CMTI:")) return MAT_CMTI;
    return MAT_ANDERE;
}

/* +CREG:/+CEREG: stat. Antwort auf die Abfrage hat die Form "+CREG: n,stat[,...]", eine unaufgeforderte Meldung "+CREG: stat[,...]".
 * abfrage = 1: Zeile ist die Antwort auf AT+CREG? . Rueckgabe 1 = ok; *stat: 0 nicht registriert, 1 Heimnetz, 2 sucht,
 * 3 abgelehnt, 4 unbekannt, 5 Roaming (EPS wie CREG). */
static inline int mat_creg(const char* z, int abfrage, int* stat) {
    const char* p;
    if (mat_beginnt(z, "+CREG:")) p = z + 6; else if (mat_beginnt(z, "+CEREG:")) p = z + 7; else return 0;
    int a, b;
    if (!mat_zahl(&p, &a)) return 0;
    if (abfrage) { mat_komma(&p); if (!mat_zahl(&p, &b)) return 0; *stat = b; }
    else *stat = a;
    return 1;
}

/* +CSQ: rssi,ber  ->  rssi 0..31 (99 = unbekannt) */
static inline int mat_csq(const char* z, int* rssi, int* ber) {
    if (!mat_beginnt(z, "+CSQ:")) return 0;
    const char* p = z + 5; int a, b = 99;
    if (!mat_zahl(&p, &a)) return 0;
    mat_komma(&p); mat_zahl(&p, &b);
    *rssi = a; *ber = b; return 1;
}
/* RSSI-Wert in dBm: 0 = -113 oder weniger, 31 = -51 oder mehr, je Stufe 2 dB; 99 -> 0 (unbekannt) */
static inline int mat_csq_dbm(int rssi) { return (rssi < 0 || rssi > 31) ? 0 : -113 + 2 * rssi; }
/* Balken 0..5 fuer die Anzeige */
static inline int mat_csq_balken(int rssi) {
    if (rssi < 0 || rssi > 31) return 0;
    if (rssi < 2) return 0;
    if (rssi < 10) return 1;
    if (rssi < 15) return 2;
    if (rssi < 20) return 3;
    if (rssi < 25) return 4;
    return 5;
}

/* +CPIN: READY | SIM PIN | SIM PUK | SIM PIN2 | SIM PUK2 | PH-SIM PIN ... */
enum { SIM_UNBEKANNT = 0, SIM_BEREIT, SIM_PIN, SIM_PUK, SIM_PIN2, SIM_PUK2, SIM_ANDERE_SPERRE, SIM_FEHLT };
static inline int mat_cpin(const char* z) {
    if (!mat_beginnt(z, "+CPIN:")) return -1;
    const char* p = z + 6; while (*p == ' ') p++;
    if (mat_gleich(p, "READY")) return SIM_BEREIT;
    if (mat_gleich(p, "SIM PIN")) return SIM_PIN;
    if (mat_gleich(p, "SIM PUK")) return SIM_PUK;
    if (mat_gleich(p, "SIM PIN2")) return SIM_PIN2;
    if (mat_gleich(p, "SIM PUK2")) return SIM_PUK2;
    return SIM_ANDERE_SPERRE;
}
/* "+CME ERROR: 10" (SIM nicht eingelegt) auf AT+CPIN? */
#define CME_SIM_FEHLT 10

/* +COPS: mode,format,"name",act  ->  Name; *act = Funktechnik (0..9), -1 wenn fehlt. Rueckgabe 1 = Name gefunden */
static inline int mat_cops(const char* z, char* name, int max, int* act) {
    if (!mat_beginnt(z, "+COPS:")) return 0;
    const char* p = z + 6; int v;
    name[0] = 0; *act = -1;
    if (!mat_zahl(&p, &v)) return 0;
    mat_komma(&p); if (!mat_zahl(&p, &v)) return 0;       /* Format */
    mat_komma(&p); while (*p == ' ') p++;
    if (*p != '"') return 0;
    p++; int n = 0; while (*p && *p != '"' && n < max - 1) name[n++] = *p++;
    name[n] = 0;
    if (*p == '"') p++;
    mat_komma(&p); if (mat_zahl(&p, &v)) *act = v;
    return 1;
}
static inline const char* mat_funktechnik(int act) {
    switch (act) {
        case 0: case 1: case 3: return "2G";
        case 2: case 4: case 5: case 6: return "3G";
        case 7: return "4G";
        case 8: return "2G";
        case 9: return "4G";
        case 10: case 11: case 12: return "5G";
    }
    return "";
}

/* "+CLIP: \"+49301234567\",145" -> Nummer (ohne Anfuehrungszeichen); Rueckgabe 1 = ok. Nur zum Anzeigen, nie in ein Protokoll. */
static inline int mat_clip(const char* z, char* nr, int max) {
    if (!mat_beginnt(z, "+CLIP:")) return 0;
    const char* p = z + 6; while (*p == ' ') p++;
    if (*p != '"') return 0;
    p++; int n = 0; while (*p && *p != '"' && n < max - 1) nr[n++] = *p++;
    nr[n] = 0; return 1;
}
/* "+CMTI: \"SM\",3" -> Speicher und Index */
static inline int mat_cmti(const char* z, char* speicher, int max, int* index) {
    if (!mat_beginnt(z, "+CMTI:")) return 0;
    const char* p = z + 6; while (*p == ' ') p++;
    if (*p != '"') return 0;
    p++; int n = 0; while (*p && *p != '"' && n < max - 1) speicher[n++] = *p++;
    speicher[n] = 0; if (*p == '"') p++;
    mat_komma(&p); return mat_zahl(&p, index);
}

/* Klartext fuer haeufige Fehlercodes (3GPP TS 27.007 Abschnitt 9.2, TS 27.005 Abschnitt 3.2.5); sonst 0 */
static inline const char* mat_cme_text(int c) {
    switch (c) {
        case 3: return "Vorgang nicht erlaubt";
        case 4: return "Vorgang nicht unterstuetzt";
        case 10: return "SIM-Karte fehlt";
        case 11: return "SIM-PIN wird verlangt";
        case 12: return "SIM-PUK wird verlangt";
        case 13: return "SIM-Fehler";
        case 14: return "SIM ist belegt";
        case 15: return "SIM ist falsch";
        case 16: return "Falsche PIN";
        case 30: return "Kein Netz";
        case 31: return "Zeitueberschreitung im Netz";
        case 32: return "Nur Notrufe erlaubt";
        case 100: return "Unbekannter Fehler";
    }
    return 0;
}
static inline const char* mat_cms_text(int c) {
    switch (c) {
        case 301: return "SMS-Dienst des Moduls nicht verfuegbar";
        case 302: return "Vorgang nicht erlaubt";
        case 303: return "Vorgang nicht unterstuetzt";
        case 304: return "Ungueltiges PDU-Format";
        case 305: return "Ungueltiges Textformat";
        case 310: return "SIM-Karte fehlt";
        case 311: return "SIM-PIN wird verlangt";
        case 313: return "SIM-Fehler";
        case 314: return "SIM ist belegt";
        case 316: return "SIM-PUK wird verlangt";
        case 321: return "Ungueltiger Speicherplatz";
        case 322: return "Speicher voll";
        case 330: return "SMS-Zentrale nicht bekannt";
        case 331: return "Kein Netz";
        case 332: return "Zeitueberschreitung im Netz";
        case 500: return "Unbekannter Fehler";
    }
    return 0;
}

/* Zeitgrenze (ms) je Befehlsart: Abfragen kurz, Netzvorgaenge und SMS-Senden lang (Richtwerte nach den
 * Zeitangaben der AT-Handbuecher; die Spezifikation selbst nennt keine festen Werte) */
static inline int mat_zeit_ms(const char* befehl) {
    if (mat_beginnt(befehl, "AT+CMGS") || mat_beginnt(befehl, "AT+CMGD")) return 60000;
    if (mat_beginnt(befehl, "AT+COPS=")) return 120000;
    if (mat_beginnt(befehl, "AT+CPIN=")) return 20000;
    if (mat_beginnt(befehl, "ATD") || mat_beginnt(befehl, "ATA")) return 30000;
    if (mat_beginnt(befehl, "AT+COPS?") || mat_beginnt(befehl, "AT+CGACT") || mat_beginnt(befehl, "AT+CGATT")) return 15000;
    if (mat_gleich(befehl, "AT")) return 1500;
    return 5000;
}

/* +CLCC: id,dir,stat,mode,mpty[,"nummer",type]  (TS 27.007 7.18). dir 0 ausgehend / 1 eingehend; stat 0 aktiv, 1 gehalten,
 * 2 waehlt, 3 klingelt beim Gegenueber, 4 eingehend, 5 wartend. Rueckgabe 1 = ok. nr: Nummer oder leer. */
static inline int mat_clcc(const char* z, int* dir, int* stat, char* nr, int max) {
    if (!mat_beginnt(z, "+CLCC:")) return 0;
    const char* p = z + 6; int id, mode, mpty;
    nr[0] = 0;
    if (!mat_zahl(&p, &id)) return 0;
    mat_komma(&p); if (!mat_zahl(&p, dir)) return 0;
    mat_komma(&p); if (!mat_zahl(&p, stat)) return 0;
    mat_komma(&p); if (!mat_zahl(&p, &mode)) return 0;
    mat_komma(&p); if (!mat_zahl(&p, &mpty)) return 0;
    mat_komma(&p); while (*p == ' ') p++;
    if (*p == '"') { p++; int n = 0; while (*p && *p != '"' && n < max - 1) nr[n++] = *p++; nr[n] = 0; }
    return 1;
}

/* +CMGL: index,stat,[alpha],length  (PDU-Modus, TS 27.005 3.4.2). stat 0 ungelesen, 1 gelesen, 2 ungesendet, 3 gesendet. */
static inline int mat_cmgl(const char* z, int* index, int* stat, int* laenge) {
    if (!mat_beginnt(z, "+CMGL:")) return 0;
    const char* p = z + 6;
    if (!mat_zahl(&p, index)) return 0;
    mat_komma(&p); if (!mat_zahl(&p, stat)) return 0;
    mat_komma(&p);
    if (*p == '"') { p++; while (*p && *p != '"') p++; if (*p == '"') p++; }   /* alpha (meist leer) */
    mat_komma(&p);
    if (!mat_zahl(&p, laenge)) return 0;
    return 1;
}

/* +CPINR: SIM PIN,2,3  ->  verbleibende Versuche (zweite Zahl). Rueckgabe 1 = ok */
static inline int mat_cpinr(const char* z, int* rest) {
    if (!mat_beginnt(z, "+CPINR:")) return 0;
    const char* p = z + 7;
    while (*p && *p != ',') p++;
    if (*p != ',') return 0;
    p++;
    return mat_zahl(&p, rest);
}

/* Hex-Zeichen? (SMS-PDU in Hexschreibweise) */
static inline int mat_ist_hex(const char* s) {
    if (!*s) return 0;
    for (; *s; s++) if (!((*s >= '0' && *s <= '9') || (*s >= 'A' && *s <= 'F') || (*s >= 'a' && *s <= 'f'))) return 0;
    return 1;
}
/* Rufnummer fuer ATD pruefen: Ziffern, +, *, #, hoechstens 30 Zeichen (damit kein weiterer AT-Befehl eingeschleust wird) */
static inline int mat_nummer_ok(const char* s) {
    int n = 0;
    for (; *s; s++, n++) if (!((*s >= '0' && *s <= '9') || *s == '+' || *s == '*' || *s == '#')) return 0;
    return n > 0 && n <= 30;
}

/* +CRSM: sw1,sw2,"antwort"  (AT+CRSM=176,12258,0,0,10 liest EF_ICCID, TS 27.007 8.18 / TS 31.102). Die 10 Bytes sind Ziffern mit
 * vertauschten Halbbytes; ein F am Ende ist Fuellung. Rueckgabe 1 = ok, out = Ziffern. */
static inline int mat_crsm_iccid(const char* z, char* out, int max) {
    if (!mat_beginnt(z, "+CRSM:")) return 0;
    const char* p = z + 6; int sw1, sw2;
    if (!mat_zahl(&p, &sw1)) return 0;
    mat_komma(&p); if (!mat_zahl(&p, &sw2)) return 0;
    if (sw1 != 144) return 0;
    mat_komma(&p); while (*p == ' ') p++;
    if (*p != '"') return 0;
    p++; int n = 0;
    while (p[0] && p[1] && p[0] != '"' && n + 2 < max) {
        char a = p[0], b = p[1];
        if (b != 'F' && b != 'f') out[n++] = b;
        if (a != 'F' && a != 'f') out[n++] = a;
        p += 2;
    }
    out[n] = 0; return n > 0;
}
/* +CNUM: "alpha","nummer",type  ->  Nummer (zweites Feld in Anfuehrungszeichen) */
static inline int mat_cnum(const char* z, char* nr, int max) {
    if (!mat_beginnt(z, "+CNUM:")) return 0;
    const char* p = z + 6; int q = 0;
    while (*p && q < 3) { if (*p == '"') q++; p++; }            /* hinter dem dritten Anfuehrungszeichen: Beginn des zweiten Feldes */
    if (q < 3) return 0;
    int n = 0; while (*p && *p != '"' && n < max - 1) nr[n++] = *p++;
    nr[n] = 0; return n > 0;
}

#endif
