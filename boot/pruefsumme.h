/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef PRUEFSUMME_H
#define PRUEFSUMME_H

/*
 * Win95OS — Pruefsumme fuer Kernel und Loader (reines C, ohne UEFI-/Kernel-
 * Abhaengigkeiten: wird von bootx64.c, bootmgr.c, dem Kernel und dem
 * Host-Werkzeug tools/mksum.c gemeinsam benutzt).
 *
 * Begleitdatei: neben jeder geprueften Datei liegt "<Name>.SUM" mit EINER
 * Textzeile:
 *
 *     W95SUM1 <Groesse dezimal> <CRC-32 hex, 8 Stellen>
 *
 *   kernel.bin            -> kernel.sum
 *   WIN95OS\SICHERUNG\KERNEL.BIN -> ...\KERNEL.SUM
 *   EFI\WIN95OS\BOOTX64.EFI -> ...\BOOTX64.SUM
 *
 * CRC-32 (IEEE, wie kernel/crc32.c und zlib) + Dateilaenge erkennt
 * Bitfehler, halb kopierte und abgeschnittene Dateien. Es ist KEIN Schutz
 * gegen absichtliche Manipulation und wird auch nicht so verkauft.
 *
 * Wichtigste Regel (siehe Dialog in pruefsumme_efi.h): eine falsche
 * Summe BLOCKIERT NIE den Start, sie fragt nur. Eine fehlende Summe ist
 * kein Fehler (aeltere Medien, von Hand kopierte Dateien).
 */

#define PS_OK     0   /* Datei passt zur Summe */
#define PS_FEHLT  1   /* keine (lesbare) Summe vorhanden -> kein Urteil moeglich */
#define PS_FALSCH 2   /* Summe vorhanden, Datei passt nicht */

struct ps_summe {
    unsigned long long groesse;
    unsigned int       crc;
};

/* Inkrementell (fuer grosse Dateien ohne alles im Speicher zu halten):
 *   unsigned c = 0xFFFFFFFFu; c = ps_crc_teil(c, block1, n1); c = ps_crc_teil(c, block2, n2);
 *   crc = ~c;                                                                              */
static inline unsigned int ps_crc_teil(unsigned int crc, const unsigned char* d, unsigned long long n) {
    static unsigned int tab[256];
    static int init = 0;
    if (!init) {
        for (unsigned i = 0; i < 256; i++) {
            unsigned c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            tab[i] = c;
        }
        init = 1;
    }
    for (unsigned long long i = 0; i < n; i++) crc = tab[(crc ^ d[i]) & 0xFFu] ^ (crc >> 8);
    return crc;
}

static inline unsigned int ps_crc32(const unsigned char* d, unsigned long long n) {
    return ~ps_crc_teil(0xFFFFFFFFu, d, n);
}

static inline void ps_berechnen(const unsigned char* d, unsigned long long n, struct ps_summe* s) {
    s->groesse = n;
    s->crc = ps_crc32(d, n);
}

static inline int ps_hexwert(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Liest "W95SUM1 <dez> <hex>" aus text (len Bytes, nicht unbedingt 0-terminiert).
 * 1 = gueltig, 0 = unlesbar. */
static inline int ps_parse(const char* t, unsigned long long len, struct ps_summe* s) {
    unsigned long long i = 0;
    const char* magic = "W95SUM1";
    for (int k = 0; k < 7; k++, i++) if (i >= len || t[i] != magic[k]) return 0;
    if (i >= len || t[i] != ' ') return 0;
    while (i < len && t[i] == ' ') i++;
    if (i >= len || t[i] < '0' || t[i] > '9') return 0;
    unsigned long long g = 0;
    while (i < len && t[i] >= '0' && t[i] <= '9') { g = g * 10 + (unsigned)(t[i] - '0'); i++; }
    if (i >= len || t[i] != ' ') return 0;
    while (i < len && t[i] == ' ') i++;
    unsigned crc = 0;
    int stellen = 0;
    while (i < len && ps_hexwert(t[i]) >= 0 && stellen < 8) { crc = (crc << 4) | (unsigned)ps_hexwert(t[i]); i++; stellen++; }
    if (stellen != 8) return 0;
    s->groesse = g;
    s->crc = crc;
    return 1;
}

/* Schreibt die Summenzeile (inkl. CRLF, ohne 0-Terminator) nach out
 * (mind. 48 Bytes), Rueckgabe: Laenge. */
static inline int ps_format(const struct ps_summe* s, char* out) {
    int p = 0;
    const char* m = "W95SUM1 ";
    while (*m) out[p++] = *m++;
    char z[24]; int zn = 0;
    unsigned long long g = s->groesse;
    if (g == 0) z[zn++] = '0';
    while (g) { z[zn++] = (char)('0' + (int)(g % 10)); g /= 10; }
    while (zn) out[p++] = z[--zn];
    out[p++] = ' ';
    for (int sh = 28; sh >= 0; sh -= 4) out[p++] = "0123456789ABCDEF"[(s->crc >> sh) & 0xF];
    out[p++] = '\r';
    out[p++] = '\n';
    return p;
}

/* Prueft daten gegen den Text der .SUM-Datei (sumtext == 0 oder unlesbar -> PS_FEHLT).
 * soll/ist (optional) werden fuer die Anzeige gefuellt. */
static inline int ps_pruefen(const unsigned char* daten, unsigned long long n,
                             const char* sumtext, unsigned long long sumlen,
                             struct ps_summe* soll, struct ps_summe* ist) {
    struct ps_summe s, i;
    ps_berechnen(daten, n, &i);
    if (ist) *ist = i;
    if (!sumtext || !ps_parse(sumtext, sumlen, &s)) return PS_FEHLT;
    if (soll) *soll = s;
    return (s.groesse == i.groesse && s.crc == i.crc) ? PS_OK : PS_FALSCH;
}

#endif /* PRUEFSUMME_H */
