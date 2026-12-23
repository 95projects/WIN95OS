/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * paketfmt.h — Format der Programmpakete (.PKG) fuer installierte Programme. Header-only, ohne Kernel-Abhaengigkeiten:
 * wird vom Kernel (paket.c) UND vom PC-Werkzeug tools/pkgbau.c / tools/pkg_test.c benutzt, damit beide dasselbe lesen.
 *
 * Aufbau (alle Zahlen little-endian):
 *   Kopf (64 Byte): "W95PKG1\0", Version (1 oder 2), Anzahl Dateien, Laenge Manifest, Laenge Dateitabelle, Laenge Daten,
 *                   CRC32 ueber alles ab Byte 64 (bei Version 2 bis vor die Endsumme), Gesamtlaenge.
 *   Manifest:       Text, Zeilen "Schluessel=Wert" (# = Kommentar).
 *   Dateitabelle:   je Datei: u16 Pfadlaenge, Pfad (relativ, '\\' als Trenner), u32 Groesse (entpackt), u32 Offset in den Daten,
 *                   nur Version 2: u32 gepackte Laenge (0 = die Datei liegt unkomprimiert vor).
 *   Daten:          die Dateien hintereinander (gepackt oder unkomprimiert).
 *   Endsumme:       nur Version 2: 32 Byte SHA-256 ueber alle Bytes davor (Kopf bis Daten).
 * Kompression: LZSS (Fenster 4095 Byte, Laenge 3..18), siehe pkg_lz_entpacken().
 *
 * Manifest-Schluessel:
 *   Name=         Pflicht; wird Ordnername (Buchstaben, Ziffern, Leerzeichen, - _ . ( ); max. 31 Zeichen)
 *   Version=      Anzeige
 *   Hersteller=   Anzeige
 *   Beschreibung= Anzeige (eine Zeile)
 *   Programm=     DATEI.ELF|Anzeigename   (1..8 mal; das erste ist das Hauptprogramm)
 *   Endung=       .EXT|DATEI.ELF          (0..8 mal; Doppelklick auf *.EXT startet DATEI.ELF mit dem Dateipfad)
 *   Rechte=       Worte, getrennt durch Komma/Leerzeichen: Dateien, Netzwerk, Mikrofon, Kamera (Keine = nichts davon).
 *                 Das System erzwingt sie fuer installierte Programme (siehe pkg_rechte_maske()); andere Worte werden nur angezeigt.
 *   Laufzeit=     Win95OS (Vorgabe) / Linux: die Programm-ELFs sind Linux-x86-64-Programme und laufen in der Linux-Laufzeit
 *                 (kernel/linux_abi.c); ihr Wurzelverzeichnis "/" ist C:\DATEN\<Name>\ROOT, "/app" der Programmordner.
 *   Symbol=       DATEI.PNG: Bilddatei im Paket (PNG, BMP, JPEG oder GIF, am besten quadratisch, 32x32 oder groesser); sie ist das
 *                 Symbol der Programme dieses Pakets in Schnellstart und Desktop. Ohne Symbol= zeigen Windows-Programme (Laufzeit=Windows)
 *                 das Symbol aus ihrer .EXE, alle anderen das allgemeine Programmsymbol.
 *   Daten=        Ja (Vorgabe) / Nein: eigenen Datenordner C:\DATEN\<Name> anlegen
 *
 * Ehrlich: keine Signatur. CRC32 und SHA-256 stehen im Paket selbst und schuetzen nur gegen Uebertragungs-/Lesefehler;
 * wer das Paket veraendert, kann beide neu berechnen. Wer die Echtheit pruefen will, vergleicht den angezeigten SHA-256
 * mit einem Wert, den der Hersteller ausserhalb des Pakets nennt.
 */
#ifndef PAKETFMT_H
#define PAKETFMT_H

#include <stdint.h>
#include <stddef.h>

#define PKG_KOPF       64
#define PKG_MAX_DATEIEN 64
#define PKG_MAX_PROG    8
#define PKG_MAX_ENDUNG  8
#define PKG_MAX_PFAD    100
#define PKG_MAX_KOMP    60
#define PKG_ENDSUMME    32            /* SHA-256 am Ende (Version 2) */
#define PKG_MAX_ENTPACKT (16u * 1024u * 1024u)   /* groesste einzelne entpackte Datei */

#include "rechte.h"   /* PKG_R_* */

enum {
    PKG_OK = 0, PKG_E_KLEIN = -1, PKG_E_MAGIC = -2, PKG_E_VERSION = -3, PKG_E_LAENGE = -4, PKG_E_CRC = -5,
    PKG_E_MANIFEST = -6, PKG_E_NAME = -7, PKG_E_PFAD = -8, PKG_E_DATEI = -9, PKG_E_PROGRAMM = -10, PKG_E_ENDUNG = -11,
    PKG_E_ANZAHL = -12, PKG_E_SHA = -13, PKG_E_PACK = -14
};

typedef struct {
    char name[32], version[16], hersteller[48], beschreibung[128], rechte[96];
    int  nprog; char prog_datei[PKG_MAX_PROG][PKG_MAX_PFAD], prog_titel[PKG_MAX_PROG][32];
    int  nend;  char end_ext[PKG_MAX_ENDUNG][8], end_datei[PKG_MAX_ENDUNG][PKG_MAX_PFAD];
    char symbol[PKG_MAX_PFAD];           /* Symbol= : Bilddatei im Paket (PNG/BMP/JPEG/GIF) fuer Schnellstart/Desktop, leer = keins */
    int  daten;                          /* 1 = eigener Datenordner */
    int  laufzeit;                       /* 0 = Win95OS-ELF, 1 = Linux (statisch gelinkt), 2 = Windows (spaeter) */
    int  gemeinsam;                      /* Wurzel=Gemeinsam: Linux-Programm nutzt die gemeinsame Linux-Wurzel \LINUX (+ Abbild \LINUX.000) statt einer eigenen */
} pkg_manifest;

typedef struct {
    pkg_manifest m;
    int      nfiles;
    uint32_t manifest_off, manifest_len;
    uint32_t tab_off, daten_off, daten_len, gesamt;
    uint32_t datei_pfad_off[PKG_MAX_DATEIEN];   /* Offset des Pfadtextes im Puffer */
    uint16_t datei_pfad_len[PKG_MAX_DATEIEN];
    uint32_t datei_off[PKG_MAX_DATEIEN];        /* Offset der Daten im Puffer */
    uint32_t datei_len[PKG_MAX_DATEIEN];        /* Groesse der fertigen Datei */
    uint32_t datei_komp[PKG_MAX_DATEIEN];       /* gepackte Laenge im Paket; 0 = unkomprimiert */
    int      version;                           /* Formatversion 1 oder 2 */
    uint8_t  sha256[32];                        /* Version 2: Endsumme (vom Paket gelesen, geprueft) */
} pkg_info;

/* ───────── kleine Hilfen ohne libc ───────── */
static inline uint32_t pkg_le32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static inline uint16_t pkg_le16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static inline void pkg_put32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static inline void pkg_put16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static inline int pkg_slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static inline void pkg_kopie(char* d, int max, const char* s, int n) {
    int i = 0;
    while (i < n && i < max - 1 && s[i]) { d[i] = s[i]; i++; }
    d[i] = 0;
}
static inline char pkg_gross(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }
static inline int pkg_gleich(const char* a, const char* b) {
    while (*a && *b) { if (pkg_gross(*a) != pkg_gross(*b)) return 0; a++; b++; }
    return *a == *b;
}
static inline int pkg_endet_auf(const char* s, const char* ende) {
    int n = pkg_slen(s), e = pkg_slen(ende);
    return n >= e && pkg_gleich(s + n - e, ende);
}

static uint32_t pkg_crc32(const uint8_t* p, uint32_t n) {
    uint32_t c = 0xFFFFFFFFu;
    for (uint32_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(c & 1)));
    }
    return ~c;
}

/* ───────── SHA-256 ───────── */
static void pkg_sha256(const uint8_t* d, uint32_t n, uint8_t out[32]) {
    static const uint32_t K[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
    uint32_t h[8] = { 0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19 };
    uint64_t gesamt = (uint64_t)n + 1 + 8;
    uint64_t bloecke = (gesamt + 63) / 64;
    for (uint64_t b = 0; b < bloecke; b++) {
        uint8_t blk[64];
        for (int i = 0; i < 64; i++) {
            uint64_t pos = b * 64 + (uint64_t)i;
            uint8_t v;
            if (pos < n) v = d[pos];
            else if (pos == n) v = 0x80;
            else if (pos >= bloecke * 64 - 8) v = (uint8_t)(((uint64_t)n * 8) >> (8 * (bloecke * 64 - 1 - pos)));
            else v = 0;
            blk[i] = v;
        }
        uint32_t w[64];
        for (int i = 0; i < 16; i++) w[i] = ((uint32_t)blk[i*4] << 24) | ((uint32_t)blk[i*4+1] << 16) | ((uint32_t)blk[i*4+2] << 8) | blk[i*4+3];
        for (int i = 16; i < 64; i++) {
            uint32_t a = w[i-15], c = w[i-2];
            uint32_t s0 = ((a >> 7) | (a << 25)) ^ ((a >> 18) | (a << 14)) ^ (a >> 3);
            uint32_t s1 = ((c >> 17) | (c << 15)) ^ ((c >> 19) | (c << 13)) ^ (c >> 10);
            w[i] = w[i-16] + s0 + w[i-7] + s1;
        }
        uint32_t a = h[0], bb = h[1], c = h[2], dd = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; i++) {
            uint32_t S1 = ((e >> 6) | (e << 26)) ^ ((e >> 11) | (e << 21)) ^ ((e >> 25) | (e << 7));
            uint32_t ch = (e & f) ^ (~e & g);
            uint32_t t1 = hh + S1 + ch + K[i] + w[i];
            uint32_t S0 = ((a >> 2) | (a << 30)) ^ ((a >> 13) | (a << 19)) ^ ((a >> 22) | (a << 10));
            uint32_t mj = (a & bb) ^ (a & c) ^ (bb & c);
            uint32_t t2 = S0 + mj;
            hh = g; g = f; f = e; e = dd + t1; dd = c; c = bb; bb = a; a = t1 + t2;
        }
        h[0] += a; h[1] += bb; h[2] += c; h[3] += dd; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    for (int i = 0; i < 8; i++) { out[i*4] = (uint8_t)(h[i] >> 24); out[i*4+1] = (uint8_t)(h[i] >> 16); out[i*4+2] = (uint8_t)(h[i] >> 8); out[i*4+3] = (uint8_t)h[i]; }
}

/* SHA-256 als 64 Hex-Zeichen (+ 0) */
static void pkg_hex(const uint8_t* d, int n, char* out) {
    static const char H[] = "0123456789ABCDEF";
    for (int i = 0; i < n; i++) { out[i*2] = H[d[i] >> 4]; out[i*2+1] = H[d[i] & 15]; }
    out[n*2] = 0;
}

/* ───────── LZSS ─────────
 * Gruppen aus einem Flag-Byte (Bit 0 zuerst; 1 = Literal, 0 = Treffer) und bis zu 8 Eintraegen.
 * Treffer: 2 Byte, b0 = Abstand low, b1 = (Abstand high 4 Bit << 4) | (Laenge - 3); Abstand 1..4095, Laenge 3..18. */
static int pkg_lz_entpacken(const uint8_t* q, uint32_t qn, uint8_t* z, uint32_t zn) {
    uint32_t qi = 0, zi = 0;
    while (zi < zn) {
        if (qi >= qn) return -1;
        uint8_t flag = q[qi++];
        for (int bit = 0; bit < 8 && zi < zn; bit++) {
            if (flag & (1u << bit)) {
                if (qi >= qn) return -1;
                z[zi++] = q[qi++];
            } else {
                if (qi + 2 > qn) return -1;
                uint32_t abst = (uint32_t)q[qi] | ((uint32_t)(q[qi + 1] >> 4) << 8);
                uint32_t len = (uint32_t)(q[qi + 1] & 15) + 3;
                qi += 2;
                if (abst == 0 || abst > zi || zi + len > zn) return -1;
                for (uint32_t k = 0; k < len; k++) { z[zi] = z[zi - abst]; zi++; }
            }
        }
    }
    return qi == qn ? 0 : -1;                     /* nichts uebrig */
}

#ifdef PKG_MIT_PACKER
/* nur fuer das PC-Werkzeug: packt q nach z (z mindestens qn + qn/8 + 16 Byte); Rueckgabe gepackte Laenge */
static uint32_t pkg_lz_packen(const uint8_t* q, uint32_t qn, uint8_t* z) {
    uint32_t qi = 0, zi = 0;
    while (qi < qn) {
        uint32_t flagpos = zi++; uint8_t flag = 0;
        for (int bit = 0; bit < 8 && qi < qn; bit++) {
            uint32_t best = 0, bestabst = 0;
            uint32_t von = qi > 4095 ? qi - 4095 : 0;
            for (uint32_t c = qi; c-- > von; ) {
                uint32_t l = 0;
                while (l < 18 && qi + l < qn && q[c + l] == q[qi + l]) l++;
                if (l > best) { best = l; bestabst = qi - c; if (l == 18) break; }
            }
            if (best >= 3) {
                z[zi++] = (uint8_t)(bestabst & 255);
                z[zi++] = (uint8_t)(((bestabst >> 8) << 4) | (best - 3));
                qi += best;
            } else { flag |= (uint8_t)(1u << bit); z[zi++] = q[qi++]; }
        }
        z[flagpos] = flag;
    }
    return zi;
}
#endif

/* Rechte-Wort(e) -> Maske. Unbekannte Woerter ("Keine", Freitext) zaehlen nicht. */
static uint32_t pkg_rechte_maske(const char* t) {
    uint32_t m = 0; int i = 0;
    while (t[i]) {
        while (t[i] && !((t[i] >= 'A' && t[i] <= 'Z') || (t[i] >= 'a' && t[i] <= 'z'))) i++;
        char w[16]; int n = 0;
        while (t[i] && ((t[i] >= 'A' && t[i] <= 'Z') || (t[i] >= 'a' && t[i] <= 'z'))) { if (n < 15) w[n++] = t[i]; i++; }
        w[n] = 0;
        if (pkg_gleich(w, "Dateien")) m |= PKG_R_DATEIEN;
        else if (pkg_gleich(w, "Netzwerk")) m |= PKG_R_NETZ;
        else if (pkg_gleich(w, "Mikrofon")) m |= PKG_R_MIKRO;
        else if (pkg_gleich(w, "Kamera")) m |= PKG_R_KAMERA;
    }
    return m;
}

/* Programmname (wird Ordnername): Buchstaben, Ziffern, Leerzeichen, - _ . ( ) ; nicht leer, nicht mit Punkt/Leerzeichen am Ende/Anfang */
static int pkg_name_ok(const char* s) {
    int n = pkg_slen(s);
    if (n < 1 || n > 31) return 0;
    if (s[0] == ' ' || s[0] == '.' || s[n - 1] == ' ' || s[n - 1] == '.') return 0;
    for (int i = 0; i < n; i++) {
        char c = s[i];
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '-' || c == '_' || c == '.' || c == '(' || c == ')';
        if (!ok) return 0;
    }
    return 1;
}

/* Relativer Pfad in einem Paket: Komponenten aus [A-Za-z0-9 _.-()], getrennt durch '\\', kein "..", nichts leer, nicht absolut */
static int pkg_pfad_ok(const char* s, int n) {
    if (n < 1 || n > PKG_MAX_PFAD) return 0;
    int komp = 0;
    for (int i = 0; i <= n; i++) {
        char c = i < n ? s[i] : '\\';
        if (c == '\\') {
            if (komp == 0 || komp > PKG_MAX_KOMP) return 0;
            if (komp == 1 && s[i - 1] == '.') return 0;
            if (komp == 2 && s[i - 1] == '.' && s[i - 2] == '.') return 0;
            if (i == n) break;
            komp = 0;
            continue;
        }
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '-' || c == '_' || c == '.' || c == '(' || c == ')';
        if (!ok) return 0;
        komp++;
    }
    return 1;
}

static int pkg_dateiname_ok(const char* s) { return pkg_pfad_ok(s, pkg_slen(s)); }

/* Manifest-Text lesen. Rueckgabe PKG_OK oder Fehlercode. Fuehrende/folgende Leerzeichen um Wert werden entfernt. */
static int pkg_manifest_lesen(const char* t, uint32_t n, pkg_manifest* m) {
    for (uint32_t i = 0; i < sizeof(*m); i++) ((char*)m)[i] = 0;
    m->daten = 1;
    uint32_t i = 0;
    while (i < n) {
        uint32_t z0 = i;
        while (i < n && t[i] != '\n' && t[i] != '\r') i++;
        uint32_t z1 = i;
        while (i < n && (t[i] == '\n' || t[i] == '\r')) i++;
        while (z0 < z1 && (t[z0] == ' ' || t[z0] == '\t')) z0++;
        if (z0 >= z1 || t[z0] == '#') continue;
        uint32_t eq = z0;
        while (eq < z1 && t[eq] != '=') eq++;
        if (eq >= z1) return PKG_E_MANIFEST;
        char key[24]; int kn = 0;
        for (uint32_t k = z0; k < eq && kn < 23; k++) if (t[k] != ' ' && t[k] != '\t') key[kn++] = t[k];
        key[kn] = 0;
        uint32_t v0 = eq + 1, v1 = z1;
        while (v0 < v1 && (t[v0] == ' ' || t[v0] == '\t')) v0++;
        while (v1 > v0 && (t[v1 - 1] == ' ' || t[v1 - 1] == '\t')) v1--;
        const char* v = t + v0; int vn = (int)(v1 - v0);
        if (pkg_gleich(key, "Name")) pkg_kopie(m->name, sizeof m->name, v, vn);
        else if (pkg_gleich(key, "Version")) pkg_kopie(m->version, sizeof m->version, v, vn);
        else if (pkg_gleich(key, "Hersteller")) pkg_kopie(m->hersteller, sizeof m->hersteller, v, vn);
        else if (pkg_gleich(key, "Beschreibung")) pkg_kopie(m->beschreibung, sizeof m->beschreibung, v, vn);
        else if (pkg_gleich(key, "Rechte")) pkg_kopie(m->rechte, sizeof m->rechte, v, vn);
        else if (pkg_gleich(key, "Symbol")) pkg_kopie(m->symbol, sizeof m->symbol, v, vn);
        else if (pkg_gleich(key, "Laufzeit")) { m->laufzeit = (vn >= 1 && (v[0] == 'L' || v[0] == 'l')) ? 1 : (vn >= 1 && (v[0] == 'W' || v[0] == 'w') && vn >= 2 && (v[1] == 'I' || v[1] == 'i')) ? 2 : 0; }
        else if (pkg_gleich(key, "Wurzel")) m->gemeinsam = (vn >= 1 && (v[0] == 'G' || v[0] == 'g'));
        else if (pkg_gleich(key, "Daten")) m->daten = !(vn >= 1 && (v[0] == 'N' || v[0] == 'n'));
        else if (pkg_gleich(key, "Programm") || pkg_gleich(key, "Endung")) {
            int bar = -1;
            for (int k = 0; k < vn; k++) if (v[k] == '|') { bar = k; break; }
            if (pkg_gleich(key, "Programm")) {
                if (m->nprog >= PKG_MAX_PROG) return PKG_E_ANZAHL;
                int dn = bar < 0 ? vn : bar;
                while (dn > 0 && v[dn - 1] == ' ') dn--;
                pkg_kopie(m->prog_datei[m->nprog], PKG_MAX_PFAD, v, dn);
                if (bar >= 0) {
                    int t0 = bar + 1; while (t0 < vn && v[t0] == ' ') t0++;
                    pkg_kopie(m->prog_titel[m->nprog], 32, v + t0, vn - t0);
                }
                m->nprog++;
            } else {
                if (bar < 0 || m->nend >= PKG_MAX_ENDUNG) return PKG_E_ENDUNG;
                int en = bar; while (en > 0 && v[en - 1] == ' ') en--;
                int t0 = bar + 1; while (t0 < vn && v[t0] == ' ') t0++;
                pkg_kopie(m->end_ext[m->nend], 8, v, en);
                pkg_kopie(m->end_datei[m->nend], PKG_MAX_PFAD, v + t0, vn - t0);
                m->nend++;
            }
        }
        /* unbekannte Schluessel werden ueberlesen (spaetere Formatversionen) */
    }
    if (!pkg_name_ok(m->name)) return PKG_E_NAME;
    if (m->nprog < 1) return PKG_E_PROGRAMM;
    for (int k = 0; k < m->nprog; k++) {
        if (!pkg_dateiname_ok(m->prog_datei[k]) || !(pkg_endet_auf(m->prog_datei[k], ".ELF") || (m->laufzeit == 2 && pkg_endet_auf(m->prog_datei[k], ".EXE")))) return PKG_E_PROGRAMM;
        if (!m->prog_titel[k][0]) {
            int dn = pkg_slen(m->prog_datei[k]) - 4;
            pkg_kopie(m->prog_titel[k], 32, m->prog_datei[k], dn);
        }
    }
    if (m->symbol[0] && !pkg_pfad_ok(m->symbol, pkg_slen(m->symbol))) return PKG_E_PFAD;
    for (int k = 0; k < m->nend; k++) {
        const char* e = m->end_ext[k];
        if (e[0] != '.' || pkg_slen(e) < 2 || pkg_slen(e) > 6) return PKG_E_ENDUNG;
        for (int q = 1; e[q]; q++) { char c = e[q]; if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) return PKG_E_ENDUNG; }
        int gefunden = 0;
        for (int q = 0; q < m->nprog; q++) if (pkg_gleich(m->prog_datei[q], m->end_datei[k])) gefunden = 1;
        if (!gefunden) return PKG_E_ENDUNG;
    }
    return PKG_OK;
}

/* Ganzes Paket pruefen und Tabelle lesen */
static int pkg_lesen(const uint8_t* b, uint32_t len, pkg_info* in) {
    if (len < PKG_KOPF) return PKG_E_KLEIN;
    static const char MAG[8] = { 'W', '9', '5', 'P', 'K', 'G', '1', 0 };
    for (int i = 0; i < 8; i++) if ((char)b[i] != MAG[i]) return PKG_E_MAGIC;
    uint32_t ver = pkg_le32(b + 8);
    if (ver != 1 && ver != 2) return PKG_E_VERSION;
    uint32_t endsumme = ver == 2 ? PKG_ENDSUMME : 0;
    uint32_t nf = pkg_le32(b + 12), ml = pkg_le32(b + 16), tl = pkg_le32(b + 20), dl = pkg_le32(b + 24), crc = pkg_le32(b + 28), ges = pkg_le32(b + 32);
    if (nf < 1 || nf > PKG_MAX_DATEIEN) return PKG_E_ANZAHL;
    if (ges != len) return PKG_E_LAENGE;
    uint64_t sum = (uint64_t)PKG_KOPF + ml + tl + dl + endsumme;
    if (sum != len) return PKG_E_LAENGE;
    if (pkg_crc32(b + PKG_KOPF, len - PKG_KOPF - endsumme) != crc) return PKG_E_CRC;
    uint8_t sha[32];
    if (ver == 2) {
        pkg_sha256(b, len - PKG_ENDSUMME, sha);
        for (int i = 0; i < 32; i++) if (sha[i] != b[len - PKG_ENDSUMME + (uint32_t)i]) return PKG_E_SHA;
    }
    for (uint32_t i = 0; i < sizeof(*in); i++) ((char*)in)[i] = 0;
    in->version = (int)ver;
    if (ver == 2) for (int i = 0; i < 32; i++) in->sha256[i] = sha[i];
    in->nfiles = (int)nf; in->manifest_off = PKG_KOPF; in->manifest_len = ml;
    in->tab_off = PKG_KOPF + ml; in->daten_off = PKG_KOPF + ml + tl; in->daten_len = dl; in->gesamt = len;
    int r = pkg_manifest_lesen((const char*)b + in->manifest_off, ml, &in->m);
    if (r != PKG_OK) return r;
    uint32_t p = in->tab_off, tend = in->tab_off + tl;
    for (uint32_t i = 0; i < nf; i++) {
        if (p + 2 > tend) return PKG_E_LAENGE;
        uint32_t pl = pkg_le16(b + p); p += 2;
        if (p + pl + 8 + (ver == 2 ? 4u : 0u) > tend) return PKG_E_LAENGE;
        if (!pkg_pfad_ok((const char*)b + p, (int)pl)) return PKG_E_PFAD;
        in->datei_pfad_off[i] = p; in->datei_pfad_len[i] = (uint16_t)pl; p += pl;
        uint32_t sz = pkg_le32(b + p), off = pkg_le32(b + p + 4), komp = 0; p += 8;
        if (ver == 2) { komp = pkg_le32(b + p); p += 4; }
        if (sz > PKG_MAX_ENTPACKT) return PKG_E_DATEI;
        if (komp != 0 && komp >= sz + sz / 8 + 16) return PKG_E_PACK;        /* gepackt darf nicht absurd groesser sein */
        if ((uint64_t)off + (komp ? komp : sz) > dl) return PKG_E_DATEI;
        in->datei_off[i] = in->daten_off + off; in->datei_len[i] = sz; in->datei_komp[i] = komp;
    }
    if (p != tend) return PKG_E_LAENGE;
    /* jedes Programm und jede Endung muss auf eine Datei im Paket zeigen */
    for (int k = 0; k < in->m.nprog; k++) {
        int g = 0;
        for (uint32_t i = 0; i < nf; i++) {
            char tmp[PKG_MAX_PFAD + 1]; pkg_kopie(tmp, sizeof tmp, (const char*)b + in->datei_pfad_off[i], in->datei_pfad_len[i]);
            if (pkg_gleich(tmp, in->m.prog_datei[k])) g = 1;
        }
        if (!g) return PKG_E_PROGRAMM;
    }
    if (in->m.symbol[0]) {                                   /* Symbol= muss auf eine Datei im Paket zeigen */
        int g = 0;
        for (uint32_t i = 0; i < nf; i++) {
            char tmp[PKG_MAX_PFAD + 1]; pkg_kopie(tmp, sizeof tmp, (const char*)b + in->datei_pfad_off[i], in->datei_pfad_len[i]);
            if (pkg_gleich(tmp, in->m.symbol)) g = 1;
        }
        if (!g) return PKG_E_DATEI;
    }
    /* Pfade duerfen sich nicht doppeln */
    for (uint32_t i = 0; i < nf; i++) for (uint32_t j = i + 1; j < nf; j++) {
        if (in->datei_pfad_len[i] != in->datei_pfad_len[j]) continue;
        char a[PKG_MAX_PFAD + 1], c[PKG_MAX_PFAD + 1];
        pkg_kopie(a, sizeof a, (const char*)b + in->datei_pfad_off[i], in->datei_pfad_len[i]);
        pkg_kopie(c, sizeof c, (const char*)b + in->datei_pfad_off[j], in->datei_pfad_len[j]);
        if (pkg_gleich(a, c)) return PKG_E_PFAD;
    }
    return PKG_OK;
}

static const char* pkg_fehlertext(int r) {
    switch (r) {
        case PKG_E_KLEIN:    return "Datei ist zu klein fuer ein Paket.";
        case PKG_E_MAGIC:    return "Das ist kein Win95OS-Programmpaket.";
        case PKG_E_VERSION:  return "Paketformat dieser Version unbekannt.";
        case PKG_E_LAENGE:   return "Paket ist unvollstaendig oder beschaedigt.";
        case PKG_E_CRC:      return "Pruefsumme stimmt nicht - Paket beschaedigt.";
        case PKG_E_MANIFEST: return "Beschreibung (Manifest) nicht lesbar.";
        case PKG_E_NAME:     return "Programmname im Paket ist ungueltig.";
        case PKG_E_PFAD:     return "Ungueltiger oder doppelter Dateipfad im Paket.";
        case PKG_E_DATEI:    return "Dateitabelle zeigt ausserhalb der Daten.";
        case PKG_E_PROGRAMM: return "Programmdatei fehlt oder ist keine .ELF.";
        case PKG_E_ENDUNG:   return "Dateiendung im Paket ungueltig.";
        case PKG_E_ANZAHL:   return "Zu viele Dateien/Eintraege im Paket.";
        case PKG_E_SHA:      return "SHA-256 stimmt nicht - Paket beschaedigt.";
        case PKG_E_PACK:     return "Gepackte Datei im Paket ist ungueltig.";
        default:             return "Unbekannter Fehler im Paket.";
    }
}

#endif
