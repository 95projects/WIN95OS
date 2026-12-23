/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef ZIPSCHREIB_H
#define ZIPSCHREIB_H
/*
 * zipschreib.h — ZIP-Archive schreiben (Header-only, ohne Systemaufrufe, damit am PC testbar: tools/zipschreib_test.c).
 *
 * Deflate in Stuecken: Die Daten kommen in beliebigen Portionen. Gepackt wird je 64 KB ein Block mit festen Huffman-Codes
 * (RFC 1951 Typ 1), die letzten 32 KB bleiben als Fenster fuer Verweise stehen. So hat eine Datei keine Groessengrenze im
 * Speicher. Das Verfahren ist dasselbe wie in kernel/deflate.c (LZ77, Hash-Ketten), nur stueckweise. Dynamische Codes
 * (Typ 2) wuerden etwa 10-20 % kleiner packen - bewusst weggelassen.
 *
 * ZIP: lokaler Kopf, Daten, danach werden CRC-32 und Groessen im lokalen Kopf nachgetragen (Zurueckspringen, kein
 * Datendeskriptor - das lesen alle Programme). Am Ende das zentrale Verzeichnis. Namen werden als UTF-8 abgelegt (Bit 11),
 * Datum/Uhrzeit im DOS-Format. Kein ZIP64: hoechstens ZS_MAX_EINTRAEGE Eintraege, jede Datei und das ganze Archiv unter 4 GB.
 *
 * Ablauf:  zs_start(z, speicher, ausgabe) -> fuer jede Datei: zs_eintrag(z, name, datum, zeit, ordner, packen) /
 *          zs_daten(z, d, n)... / zs_eintrag_ende(z) -> zs_ende(z). Rueckgabe jeweils 0 = ok, sonst Fehler (z->fehler).
 */
#include <stdint.h>

#define ZS_FENSTER   32768
#define ZS_STUECK    65536
#define ZS_PUF       (ZS_FENSTER + ZS_STUECK)
#define ZS_HASH      32768
#define ZS_KETTE     24
#define ZS_AUSPUF    65536
#define ZS_MAX_EINTRAEGE 16000
#define ZS_NAMEN     (2u * 1024u * 1024u)

/* Ausgabe: schreiben (0 = ok) und an eine Position springen (fuer das Nachtragen im lokalen Kopf) */
struct zs_ausgabe {
    int (*schreib)(void* u, const void* d, uint32_t n);
    int (*springe)(void* u, uint64_t pos);
    void* u;
};

struct zs_zentral { uint32_t name_ab, crc, gr_gepackt, gr, kopf_pos; uint16_t name_len, methode, datum, zeit; uint8_t ordner; };

/* Arbeitsspeicher (gross, vom Aufrufer, z. B. per sys_alloc): zs_speicher_groesse() Byte */
struct zs_speicher {
    uint8_t puf[ZS_PUF];
    int32_t kopf[ZS_HASH];
    int32_t vor[ZS_FENSTER];
    uint8_t aus[ZS_AUSPUF + 16];
    struct zs_zentral zentral[ZS_MAX_EINTRAEGE];
    char namen[ZS_NAMEN];
};
static inline uint32_t zs_speicher_groesse(void) { return (uint32_t)sizeof(struct zs_speicher); }

struct zs {
    struct zs_speicher* s;
    struct zs_ausgabe a;
    uint64_t pos;                 /* aktuelle Schreibposition im Archiv */
    int n; uint32_t namen_n;
    /* laufender Eintrag */
    int offen, packen;
    uint32_t crc, gr, gr_gepackt;
    int hist, neu;                /* Fenster im Puffer: [0, hist) alt, [hist, hist+neu) noch zu packen */
    uint32_t bits, nbits, aus_n;
    int zaehlen_nur;              /* 1 = nur zaehlen (Probelauf), nichts schreiben */
    char fehler[96];
};

static inline void zs_fehler(struct zs* z, const char* t) { if (!z->fehler[0]) { int i = 0; while (t[i] && i < 95) { z->fehler[i] = t[i]; i++; } z->fehler[i] = 0; } }

/* ── CRC-32 ── */
static uint32_t zs_crc_tab[256]; static int zs_crc_bereit;
static inline uint32_t zs_crc(uint32_t c, const uint8_t* d, uint32_t n) {
    if (!zs_crc_bereit) { for (uint32_t i = 0; i < 256; i++) { uint32_t k = i; for (int j = 0; j < 8; j++) k = (k & 1) ? 0xEDB88320u ^ (k >> 1) : k >> 1; zs_crc_tab[i] = k; } zs_crc_bereit = 1; }
    c = ~c; while (n--) c = zs_crc_tab[(c ^ *d++) & 0xFF] ^ (c >> 8); return ~c;
}

/* ── Ausgabe ── */
static inline int zs_roh(struct zs* z, const void* d, uint32_t n) {
    if (z->fehler[0]) return -1;
    if (z->zaehlen_nur) { z->pos += n; return 0; }
    if (z->a.schreib(z->a.u, d, n) != 0) { zs_fehler(z, "Schreiben fehlgeschlagen (Datentraeger voll?)"); return -1; }
    z->pos += n; return 0;
}
static inline void zs_aus_leeren(struct zs* z) { if (z->aus_n) { zs_roh(z, z->s->aus, z->aus_n); z->gr_gepackt += z->aus_n; z->aus_n = 0; } }
static inline void zs_bits(struct zs* z, uint32_t wert, int anzahl) {   /* LSB zuerst */
    z->bits |= wert << z->nbits; z->nbits += (uint32_t)anzahl;
    while (z->nbits >= 8) { z->s->aus[z->aus_n++] = (uint8_t)z->bits; z->bits >>= 8; z->nbits -= 8; if (z->aus_n >= ZS_AUSPUF) zs_aus_leeren(z); }
}
static inline uint32_t zs_umkehren(uint32_t c, int len) { uint32_t r = 0; for (int i = 0; i < len; i++) { r = (r << 1) | (c & 1); c >>= 1; } return r; }
static inline void zs_symbol(struct zs* z, int s) {
    if (s < 144) zs_bits(z, zs_umkehren(0x30 + (uint32_t)s, 8), 8);
    else if (s < 256) zs_bits(z, zs_umkehren(0x190 + (uint32_t)(s - 144), 9), 9);
    else if (s < 280) zs_bits(z, zs_umkehren((uint32_t)(s - 256), 7), 7);
    else zs_bits(z, zs_umkehren(0xC0 + (uint32_t)(s - 280), 8), 8);
}
static const uint16_t zs_lbasis[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
static const uint8_t  zs_lext[29]   = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
static const uint16_t zs_dbasis[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
static const uint8_t  zs_dext[30]   = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };
static inline void zs_paar(struct zs* z, int len, int dist) {
    int i = 28; while (zs_lbasis[i] > len) i--;
    zs_symbol(z, 257 + i);
    if (zs_lext[i]) zs_bits(z, (uint32_t)(len - zs_lbasis[i]), zs_lext[i]);
    int d = 29; while (zs_dbasis[d] > dist) d--;
    zs_bits(z, zs_umkehren((uint32_t)d, 5), 5);
    if (zs_dext[d]) zs_bits(z, (uint32_t)(dist - zs_dbasis[d]), zs_dext[d]);
}
static inline uint32_t zs_hash(const uint8_t* p) { return ((uint32_t)p[0] << 10 ^ (uint32_t)p[1] << 5 ^ p[2]) & (ZS_HASH - 1); }

static inline void zs_deflate_start(struct zs* z) {
    for (int i = 0; i < ZS_HASH; i++) z->s->kopf[i] = -1;
    z->hist = 0; z->neu = 0; z->bits = 0; z->nbits = 0; z->aus_n = 0;
}
/* Einen Block aus den gesammelten Daten [hist, hist+neu) packen (nicht der letzte) und das Fenster nachruecken */
static inline void zs_block(struct zs* z) {
    uint8_t* b = z->s->puf; int32_t* kopf = z->s->kopf; int32_t* vor = z->s->vor;
    int ende = z->hist + z->neu;
    zs_bits(z, 0, 1); zs_bits(z, 1, 2);            /* nicht letzter Block, feste Codes */
    int i = z->hist;
    while (i < ende) {
        int best = 0, bdist = 0;
        if (i + 3 <= ende) {
            uint32_t h = zs_hash(b + i);
            int32_t k = kopf[h]; int kette = ZS_KETTE;
            int maxl = ende - i; if (maxl > 258) maxl = 258;
            while (k >= 0 && i - k <= ZS_FENSTER && kette-- > 0) {
                if (b[k + best] == b[i + best] && b[k] == b[i]) {
                    int l = 0; while (l < maxl && b[k + l] == b[i + l]) l++;
                    if (l > best) { best = l; bdist = i - k; if (l == maxl) break; }
                }
                int32_t nk = vor[k & (ZS_FENSTER - 1)];
                if (nk >= k) break;
                k = nk;
            }
            vor[i & (ZS_FENSTER - 1)] = kopf[h]; kopf[h] = i;
        }
        if (best >= 3) {
            zs_paar(z, best, bdist);
            for (int j = 1; j < best; j++) { int q = i + j; if (q + 3 > ende) break; uint32_t h = zs_hash(b + q); vor[q & (ZS_FENSTER - 1)] = kopf[h]; kopf[h] = q; }
            i += best;
        } else { zs_symbol(z, b[i]); i++; }
    }
    zs_symbol(z, 256);
    /* Fenster nachruecken: die letzten 32 KB bleiben. Die Verschiebung ist immer ein Vielfaches von 32 KB, damit die
     * Ringindizes in vor[] gleich bleiben (volle Stuecke sind 64 KB; nur das allerletzte Stueck ist kuerzer). */
    if (ende > ZS_FENSTER) {
        int schieb = ende - ZS_FENSTER;
        if (schieb % ZS_FENSTER == 0) {
            for (int j = 0; j < ZS_FENSTER; j++) b[j] = b[j + schieb];
            for (int j = 0; j < ZS_HASH; j++) kopf[j] = kopf[j] >= schieb ? kopf[j] - schieb : -1;
            for (int j = 0; j < ZS_FENSTER; j++) vor[j] = vor[j] >= schieb ? vor[j] - schieb : -1;
            z->hist = ZS_FENSTER;
        } else z->hist = ende;            /* kommt nur nach dem letzten (kurzen) Stueck vor - danach wird nichts mehr gepackt */
    } else z->hist = ende;
    z->neu = 0;
}
static inline void zs_deflate_ende(struct zs* z) {
    if (z->neu) zs_block(z);
    zs_bits(z, 1, 1); zs_bits(z, 1, 2); zs_symbol(z, 256);   /* leerer letzter Block */
    if (z->nbits) zs_bits(z, 0, 8 - (int)z->nbits);
    zs_aus_leeren(z);
}
static inline void zs_deflate_daten(struct zs* z, const uint8_t* d, uint32_t n) {
    while (n) {
        uint32_t frei = (uint32_t)(ZS_STUECK - z->neu);
        uint32_t k = n < frei ? n : frei;
        uint8_t* p = z->s->puf + z->hist + z->neu;
        for (uint32_t i = 0; i < k; i++) p[i] = d[i];
        z->neu += (int)k; d += k; n -= k;
        if (z->neu == ZS_STUECK) zs_block(z);
    }
}

/* Lohnt sich Packen? Probelauf ueber den Anfang der Daten (bis 64 KB): 1 = ja (Ergebnis kleiner als 95 %) */
static inline int zs_lohnt(struct zs* z, const uint8_t* d, uint32_t n) {
    if (n < 64) return 0;
    if (n > ZS_STUECK) n = ZS_STUECK;
    uint64_t pos = z->pos; uint32_t gg = z->gr_gepackt;
    z->zaehlen_nur = 1; z->gr_gepackt = 0;
    zs_deflate_start(z); zs_deflate_daten(z, d, n); zs_deflate_ende(z);
    uint32_t ergebnis = z->gr_gepackt;
    z->zaehlen_nur = 0; z->pos = pos; z->gr_gepackt = gg;
    return (uint64_t)ergebnis * 100 < (uint64_t)n * 95;
}

/* ── ZIP ── */
static inline void zs_le16(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static inline void zs_le32(uint8_t* p, uint32_t v) { zs_le16(p, v); zs_le16(p + 2, v >> 16); }

static inline int zs_start(struct zs* z, struct zs_speicher* s, struct zs_ausgabe a) {
    uint8_t* zz = (uint8_t*)z; for (uint32_t i = 0; i < sizeof *z; i++) zz[i] = 0;
    z->s = s; z->a = a; return 0;
}
/* Latin-1 -> UTF-8 in den Namensspeicher; Rueckgabe Laenge in Byte, -1 = kein Platz */
static inline int zs_name_ablegen(struct zs* z, const char* name, int ordner) {
    uint32_t ab = z->namen_n, n = 0;
    for (const unsigned char* p = (const unsigned char*)name; *p; p++) {
        if (ab + n + 3 >= ZS_NAMEN) return -1;
        unsigned c = *p == '\\' ? '/' : *p;
        if (c < 0x80) z->s->namen[ab + n++] = (char)c;
        else { z->s->namen[ab + n++] = (char)(0xC0 | (c >> 6)); z->s->namen[ab + n++] = (char)(0x80 | (c & 0x3F)); }
    }
    if (ordner && (n == 0 || z->s->namen[ab + n - 1] != '/')) z->s->namen[ab + n++] = '/';
    if (n > 0xFFFF) return -1;
    return (int)n;
}
/* Neuen Eintrag beginnen. name: Pfad im Archiv mit '/' (Latin-1), ordner: 1 = Verzeichniseintrag (ohne Daten).
 * packen: 1 = Deflate, 0 = gespeichert. datum/zeit: DOS-Format wie im FAT-Verzeichnis. */
static inline int zs_eintrag(struct zs* z, const char* name, uint16_t datum, uint16_t zeit, int ordner, int packen) {
    if (z->fehler[0]) return -1;
    if (z->n >= ZS_MAX_EINTRAEGE) { zs_fehler(z, "Zu viele Dateien fuer ein ZIP-Archiv ohne ZIP64"); return -1; }
    int nl = zs_name_ablegen(z, name, ordner);
    if (nl <= 0) { zs_fehler(z, "Zu viele oder zu lange Dateinamen"); return -1; }
    struct zs_zentral* e = &z->s->zentral[z->n];
    if (z->pos >= 0xFFFFFFFFull) { zs_fehler(z, "Archiv wuerde groesser als 4 GB (ZIP64 gibt es nicht)"); return -1; }
    e->name_ab = z->namen_n; e->name_len = (uint16_t)nl; e->kopf_pos = (uint32_t)z->pos;
    e->methode = (uint16_t)(ordner ? 0 : packen ? 8 : 0); e->datum = datum; e->zeit = zeit; e->ordner = (uint8_t)(ordner != 0);
    z->namen_n += (uint32_t)nl;
    uint8_t k[30];
    zs_le32(k, 0x04034B50); zs_le16(k + 4, 20); zs_le16(k + 6, 0x0800); zs_le16(k + 8, e->methode);
    zs_le16(k + 10, zeit); zs_le16(k + 12, datum); zs_le32(k + 14, 0); zs_le32(k + 18, 0); zs_le32(k + 22, 0);
    zs_le16(k + 26, (uint32_t)nl); zs_le16(k + 28, 0);
    if (zs_roh(z, k, 30) || zs_roh(z, z->s->namen + e->name_ab, (uint32_t)nl)) return -1;
    z->offen = 1; z->packen = e->methode == 8; z->crc = 0; z->gr = 0; z->gr_gepackt = 0;
    if (z->packen) zs_deflate_start(z);
    return 0;
}
static inline int zs_daten(struct zs* z, const uint8_t* d, uint32_t n) {
    if (!z->offen || z->fehler[0]) return -1;
    if ((uint64_t)z->gr + n >= 0xFFFFFFFFull) { zs_fehler(z, "Datei groesser als 4 GB (ZIP64 gibt es nicht)"); return -1; }
    z->crc = zs_crc(z->crc, d, n); z->gr += n;
    if (z->packen) zs_deflate_daten(z, d, n);
    else { if (zs_roh(z, d, n)) return -1; z->gr_gepackt += n; }
    return z->fehler[0] ? -1 : 0;
}
static inline int zs_eintrag_ende(struct zs* z) {
    if (!z->offen) return -1;
    if (z->packen) zs_deflate_ende(z);
    z->offen = 0;
    if (z->fehler[0]) return -1;
    struct zs_zentral* e = &z->s->zentral[z->n];
    e->crc = z->crc; e->gr = z->gr; e->gr_gepackt = z->gr_gepackt;
    /* CRC und Groessen im lokalen Kopf nachtragen */
    uint8_t k[12]; zs_le32(k, e->crc); zs_le32(k + 4, e->gr_gepackt); zs_le32(k + 8, e->gr);
    uint64_t hier = z->pos;
    if (z->a.springe(z->a.u, (uint64_t)e->kopf_pos + 14) != 0 || z->a.schreib(z->a.u, k, 12) != 0 || z->a.springe(z->a.u, hier) != 0) {
        zs_fehler(z, "Nachtragen im Archiv fehlgeschlagen"); return -1;
    }
    z->n++;
    return 0;
}
static inline int zs_ende(struct zs* z) {
    if (z->fehler[0]) return -1;
    uint64_t zentral_ab = z->pos;
    for (int i = 0; i < z->n; i++) {
        struct zs_zentral* e = &z->s->zentral[i];
        uint8_t k[46];
        zs_le32(k, 0x02014B50); zs_le16(k + 4, 20); zs_le16(k + 6, 20); zs_le16(k + 8, 0x0800); zs_le16(k + 10, e->methode);
        zs_le16(k + 12, e->zeit); zs_le16(k + 14, e->datum); zs_le32(k + 16, e->crc); zs_le32(k + 20, e->gr_gepackt); zs_le32(k + 24, e->gr);
        zs_le16(k + 28, e->name_len); zs_le16(k + 30, 0); zs_le16(k + 32, 0); zs_le16(k + 34, 0); zs_le16(k + 36, 0);
        zs_le32(k + 38, e->ordner ? 0x10u : 0x20u); zs_le32(k + 42, e->kopf_pos);
        if (zs_roh(z, k, 46) || zs_roh(z, z->s->namen + e->name_ab, e->name_len)) return -1;
    }
    uint64_t laenge = z->pos - zentral_ab;
    if (z->pos >= 0xFFFFFFFFull) { zs_fehler(z, "Archiv groesser als 4 GB (ZIP64 gibt es nicht)"); return -1; }
    uint8_t k[22];
    zs_le32(k, 0x06054B50); zs_le16(k + 4, 0); zs_le16(k + 6, 0); zs_le16(k + 8, (uint32_t)z->n); zs_le16(k + 10, (uint32_t)z->n);
    zs_le32(k + 12, (uint32_t)laenge); zs_le32(k + 16, (uint32_t)zentral_ab); zs_le16(k + 20, 0);
    return zs_roh(z, k, 22);
}
#endif
