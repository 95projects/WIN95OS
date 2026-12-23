/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef ARCHIV_H
#define ARCHIV_H
/*
 * archiv.h — Archiv- und Abbildleser (nur Lesen) fuer das Programm "Archive".
 *
 * Formate: ZIP (gespeichert/Deflate, ZIP64), GZ (eine Datei), TGZ/TAR.GZ, TAR (ustar, GNU-Langnamen, pax-Pfade),
 * ISO 9660 (mit Joliet-Langnamen), FAT-Abbilder (FAT12/16/32, Diskette oder Festplatte mit MBR, lange Namen).
 * Keine Abhaengigkeit von w95lib: Zugriff ueber Rueckrufe (lies/schreib), damit derselbe Code auf dem Host getestet werden kann.
 * Nicht unterstuetzt: Verschluesselung, ZIP-Verfahren ausser 0 und 8, BZ2/XZ/7z/RAR, Rock-Ridge-Namen, mehrteilige ZIPs.
 */
#include <stdint.h>

#define AR_NAME 200
enum { AR_KEINE = 0, AR_ZIP = 1, AR_GZ, AR_TGZ, AR_TAR, AR_ISO, AR_FAT, AR_7Z };

typedef int (*ar_lies_fn)(void* u, uint64_t off, void* buf, uint32_t n);      /* Rueckgabe: gelesene Bytes (< n = Ende), < 0 Fehler */
typedef int (*ar_schreib_fn)(void* u, const uint8_t* d, uint32_t n);          /* 0 = ok, sonst Abbruch */

struct ar_eintrag {
    char     name[AR_NAME];     /* Pfad mit '/' , Ordner ohne abschliessenden '/' */
    uint64_t groesse;           /* ungepackt */
    uint64_t gepackt;
    uint64_t off;               /* ZIP: Kopfposition; TAR/TGZ: Datenanfang im (entpackten) Strom; ISO: Byteposition; FAT: erster Cluster */
    uint32_t crc;
    uint16_t meth;              /* ZIP-Verfahren */
    uint16_t flags;             /* ZIP-Bits */
    uint8_t  ordner;
};

struct ar {
    int art;
    ar_lies_fn lies; void* u; uint64_t gesamt;
    struct ar_eintrag* e; int n, cap;
    char fehler[100];           /* Grund, wenn Oeffnen oder Entpacken scheiterte */
    char info[160];             /* eine Zeile zum Format */
    int abgeschnitten;          /* mehr Eintraege als cap */
    /* ISO */
    int joliet;
    /* FAT */
    uint64_t fat_basis; uint32_t bps, spc, rsv, nfat, rootent, fatsz, tot, rootclus, datastart_sec, rootsec, nclus; int fattyp;
    uint8_t fatsec_cache[4096]; int64_t fatsec_nr;
    /* GZ */
    uint32_t gz_isize, gz_crc; uint64_t gz_start, gz_ende;
    int nfehler;                /* beim Entpacken: Eintraege, die nicht gingen */
    uint8_t sc[12][4096];       /* Arbeitspuffer je Rekursionstiefe (ISO/FAT) */
};

/* ───────────── Hilfen ───────────── */
static inline void ar_cpy(void* d, const void* s, uint32_t n) { uint8_t* a = (uint8_t*)d; const uint8_t* b = (const uint8_t*)s; while (n--) *a++ = *b++; }
static inline int ar_len(const char* s) { int n = 0; while (s[n]) n++; return n; }
static inline void ar_scopy(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static inline void ar_sapp(char* d, const char* s, int max) { int n = ar_len(d), i = 0; while (s[i] && n < max - 1) d[n++] = s[i++]; d[n] = 0; }
static inline uint32_t ar_u16(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }
static inline uint32_t ar_u32(const uint8_t* p) { return ar_u16(p) | (ar_u16(p + 2) << 16); }
static inline uint64_t ar_u64(const uint8_t* p) { return (uint64_t)ar_u32(p) | ((uint64_t)ar_u32(p + 4) << 32); }
static inline uint32_t ar_b32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static inline void ar_fehler(struct ar* a, const char* t) { if (!a->fehler[0]) ar_scopy(a->fehler, t, sizeof a->fehler); }
static inline void ar_zahl(char* d, uint64_t v, int max) { char t[24]; int l = 0; if (!v) t[l++] = '0'; while (v) { t[l++] = (char)('0' + v % 10); v /= 10; } int n = ar_len(d); while (l && n < max - 1) d[n++] = t[--l]; d[n] = 0; }

static uint32_t ar_crc_tab[256]; static int ar_crc_init;
static inline uint32_t ar_crc(uint32_t c, const uint8_t* d, uint32_t n) {
    if (!ar_crc_init) { for (uint32_t i = 0; i < 256; i++) { uint32_t x = i; for (int k = 0; k < 8; k++) x = (x & 1) ? 0xEDB88320u ^ (x >> 1) : x >> 1; ar_crc_tab[i] = x; } ar_crc_init = 1; }
    c = ~c; while (n--) c = ar_crc_tab[(c ^ *d++) & 255] ^ (c >> 8); return ~c;
}

static inline int ar_utf8_ok(const uint8_t* s, int n) {      /* gueltiges UTF-8 mit mind. einem Mehrbytezeichen */
    int multi = 0;
    for (int i = 0; i < n; ) { uint8_t c = s[i]; int k = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1; if (k < 0 || i + k >= n + 0 && k) return 0; for (int j = 1; j <= k; j++) if ((s[i + j] & 0xC0) != 0x80) return 0; if (k) multi = 1; i += 1 + k; }
    return multi;
}
/* Namen auf Latin-1 (die Schrift des Systems): UTF-8 -> Latin-1, CP437 -> Latin-1, Rest '_' */
static const uint8_t ar_cp437[128] = {
    0xC7,0xFC,0xE9,0xE2,0xE4,0xE0,0xE5,0xE7,0xEA,0xEB,0xE8,0xEF,0xEE,0xEC,0xC4,0xC5, 0xC9,0xE6,0xC6,0xF4,0xF6,0xF2,0xFB,0xF9,0xFF,0xD6,0xDC,0xA2,0xA3,0xA5,'P','f',
    0xE1,0xED,0xF3,0xFA,0xF1,0xD1,0xAA,0xBA,0xBF,'_',0xAC,0xBD,0xBC,0xA1,0xAB,0xBB, '_','_','_','|','+','+','+','+','+','+','|','+','+','+','+','+',
    '+','+','+','+','-','+','+','+','+','+','+','+','+','=','+','+', '+','+','+','+','+','+','+','+','+','+','+','_','_','_','_','_',
    '_',0xDF,'_','_','_','_',0xB5,'_','_','_','_','_','_','_','_','_', '=',0xB1,'_','_','_','_',0xF7,'_',0xB0,0xB7,0xB7,'_',0x6E,0xB2,'_','_' };
static inline void ar_name_latin1(char* d, int max, const uint8_t* s, int n, int utf8) {
    int o = 0;
    for (int i = 0; i < n && o < max - 1; ) {
        uint8_t c = s[i]; uint32_t cp;
        if (c < 0x80) { cp = c; i++; }
        else if (utf8 && (c & 0xE0) == 0xC0 && i + 1 < n) { cp = ((c & 0x1Fu) << 6) | (s[i + 1] & 0x3Fu); i += 2; if (cp > 255) cp = '_'; }
        else if (utf8 && (c & 0xF0) == 0xE0 && i + 2 < n) { cp = '_'; i += 3; }
        else if (utf8 && (c & 0xF8) == 0xF0 && i + 3 < n) { cp = '_'; i += 4; }
        else if (utf8) { cp = c; i++; }
        else { cp = ar_cp437[c - 128]; i++; }
        if (cp == '\\') cp = '/';
        if (cp < 32) cp = '_';
        d[o++] = (char)cp;
    }
    d[o] = 0;
}
static inline int ar_neu(struct ar* a, const char* name) {
    if (a->n >= a->cap) { a->abgeschnitten = 1; return -1; }
    struct ar_eintrag* e = &a->e[a->n++]; uint8_t* p = (uint8_t*)e; for (uint32_t i = 0; i < sizeof *e; i++) p[i] = 0;
    ar_scopy(e->name, name, AR_NAME); return a->n - 1;
}

/* ───────────── Inflate (Strom, 32-KB-Fenster) ───────────── */
struct ar_huff { uint16_t count[16]; uint16_t symbol[288]; };
struct ar_inf {
    ar_lies_fn lies; void* u; uint64_t pos, ende;           /* Eingabe: lies(u, pos ...) bis ende (exklusiv) */
    uint8_t ib[4096]; uint32_t in_n, in_p;
    uint32_t bitbuf; int bitcnt; int err;
    uint8_t win[32768]; uint32_t wpos;
    uint8_t ob[16384]; uint32_t on;
    ar_schreib_fn aus; void* au; uint64_t aus_n; uint32_t crc; int abbruch;
    struct ar_huff lenc, distc;
};
static inline int ar_inf_byte(struct ar_inf* s) {
    if (s->in_p >= s->in_n) {
        uint64_t rest = s->ende > s->pos ? s->ende - s->pos : 0;
        if (!rest) { s->err = 1; return 0; }
        uint32_t k = rest > sizeof s->ib ? (uint32_t)sizeof s->ib : (uint32_t)rest;
        int r = s->lies(s->u, s->pos, s->ib, k);
        if (r <= 0) { s->err = 1; return 0; }
        s->pos += (uint64_t)r; s->in_n = (uint32_t)r; s->in_p = 0;
    }
    return s->ib[s->in_p++];
}
static inline uint32_t ar_inf_bits(struct ar_inf* s, int need) {
    uint32_t v = s->bitbuf;
    while (s->bitcnt < need) { v |= (uint32_t)ar_inf_byte(s) << s->bitcnt; s->bitcnt += 8; }
    s->bitbuf = v >> need; s->bitcnt -= need;
    return v & ((1u << need) - 1);
}
static inline int ar_inf_flush(struct ar_inf* s) {
    if (s->on && !s->abbruch) {
        s->crc = ar_crc(s->crc, s->ob, s->on);
        if (s->aus && s->aus(s->au, s->ob, s->on)) s->abbruch = 1;
        s->aus_n += s->on;
    }
    s->on = 0; return s->abbruch;
}
static inline void ar_inf_aus(struct ar_inf* s, uint8_t b) {
    s->win[s->wpos & 32767] = b; s->wpos++; s->ob[s->on++] = b;
    if (s->on == sizeof s->ob) ar_inf_flush(s);
}
static inline int ar_huff_bauen(struct ar_huff* h, const uint8_t* len, int n) {
    for (int i = 0; i < 16; i++) h->count[i] = 0;
    for (int i = 0; i < n; i++) h->count[len[i]]++;
    if (h->count[0] == n) return 0;
    int left = 1; for (int l = 1; l < 16; l++) { left <<= 1; left -= h->count[l]; if (left < 0) return -1; }
    uint16_t offs[16]; offs[1] = 0; for (int l = 1; l < 15; l++) offs[l + 1] = (uint16_t)(offs[l] + h->count[l]);
    for (int i = 0; i < n; i++) if (len[i]) h->symbol[offs[len[i]]++] = (uint16_t)i;
    return left;
}
static inline int ar_huff_dek(struct ar_inf* s, const struct ar_huff* h) {
    int code = 0, first = 0, index = 0;
    for (int l = 1; l < 16; l++) {
        code |= (int)ar_inf_bits(s, 1);
        int count = h->count[l];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count; first += count; first <<= 1; code <<= 1;
        if (s->err) return -1;
    }
    return -1;
}
/* Roh-Deflate ab s->pos. 0 = ok, <0 Fehler (-1 Daten, -2 Abbruch durch Schreiber) */
static inline int ar_inflate(struct ar_inf* s) {
    static const uint16_t lbase[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
    static const uint8_t  lext[29]  = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
    static const uint16_t dbase[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
    static const uint8_t  dext[30]  = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };
    static const uint8_t  ord[19]   = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
    int fin;
    do {
        fin = (int)ar_inf_bits(s, 1);
        int typ = (int)ar_inf_bits(s, 2);
        if (s->err) return -1;
        if (typ == 0) {
            s->bitbuf = 0; s->bitcnt = 0;
            uint32_t l = (uint32_t)ar_inf_byte(s); l |= (uint32_t)ar_inf_byte(s) << 8;
            uint32_t nl = (uint32_t)ar_inf_byte(s); nl |= (uint32_t)ar_inf_byte(s) << 8;
            if (s->err || (l ^ 0xFFFF) != nl) return -1;
            while (l--) { int b = ar_inf_byte(s); if (s->err) return -1; ar_inf_aus(s, (uint8_t)b); if (s->abbruch) return -2; }
        } else if (typ == 1 || typ == 2) {
            uint8_t lens[320];
            if (typ == 1) {
                int i = 0; for (; i < 144; i++) lens[i] = 8; for (; i < 256; i++) lens[i] = 9; for (; i < 280; i++) lens[i] = 7; for (; i < 288; i++) lens[i] = 8;
                ar_huff_bauen(&s->lenc, lens, 288);
                for (i = 0; i < 30; i++) lens[i] = 5;
                ar_huff_bauen(&s->distc, lens, 30);
            } else {
                int nlen = (int)ar_inf_bits(s, 5) + 257, ndist = (int)ar_inf_bits(s, 5) + 1, ncode = (int)ar_inf_bits(s, 4) + 4;
                if (nlen > 286 || ndist > 30) return -1;
                int i = 0; for (; i < ncode; i++) lens[ord[i]] = (uint8_t)ar_inf_bits(s, 3);
                for (; i < 19; i++) lens[ord[i]] = 0;
                struct ar_huff ch; if (ar_huff_bauen(&ch, lens, 19) != 0) return -1;
                i = 0;
                while (i < nlen + ndist) {
                    int sym = ar_huff_dek(s, &ch);
                    if (sym < 0 || s->err) return -1;
                    if (sym < 16) lens[i++] = (uint8_t)sym;
                    else {
                        int rep; uint8_t prev = 0;
                        if (sym == 16) { if (i == 0) return -1; prev = lens[i - 1]; rep = 3 + (int)ar_inf_bits(s, 2); }
                        else if (sym == 17) rep = 3 + (int)ar_inf_bits(s, 3);
                        else rep = 11 + (int)ar_inf_bits(s, 7);
                        if (i + rep > nlen + ndist) return -1;
                        while (rep--) lens[i++] = prev;
                    }
                }
                if (lens[256] == 0) return -1;
                int e1 = ar_huff_bauen(&s->lenc, lens, nlen); if (e1 < 0 || (e1 > 0 && nlen - s->lenc.count[0] != 1)) return -1;
                int e2 = ar_huff_bauen(&s->distc, lens + nlen, ndist); if (e2 < 0 || (e2 > 0 && ndist - s->distc.count[0] != 1)) return -1;
            }
            for (;;) {
                int sym = ar_huff_dek(s, &s->lenc);
                if (sym < 0 || s->err) return -1;
                if (sym < 256) { ar_inf_aus(s, (uint8_t)sym); if (s->abbruch) return -2; }
                else if (sym == 256) break;
                else {
                    sym -= 257; if (sym >= 29) return -1;
                    uint32_t len = lbase[sym] + ar_inf_bits(s, lext[sym]);
                    int ds = ar_huff_dek(s, &s->distc); if (ds < 0 || ds >= 30) return -1;
                    uint32_t dist = dbase[ds] + ar_inf_bits(s, dext[ds]);
                    if (s->err || dist > s->wpos) return -1;
                    while (len--) { ar_inf_aus(s, s->win[(s->wpos - dist) & 32767]); if (s->abbruch) return -2; }
                }
            }
        } else return -1;
    } while (!fin);
    ar_inf_flush(s);
    return s->abbruch ? -2 : 0;
}
static inline void ar_inf_start(struct ar_inf* s, ar_lies_fn lies, void* u, uint64_t pos, uint64_t ende, ar_schreib_fn aus, void* au) {
    uint8_t* p = (uint8_t*)s; (void)p;
    s->lies = lies; s->u = u; s->pos = pos; s->ende = ende; s->in_n = s->in_p = 0; s->bitbuf = 0; s->bitcnt = 0; s->err = 0;
    s->wpos = 0; s->on = 0; s->aus = aus; s->au = au; s->aus_n = 0; s->crc = 0; s->abbruch = 0;
}

/* ───────────── ZIP ───────────── */
static inline int ar_zip_oeffnen(struct ar* a) {
    uint32_t tail = a->gesamt > 65557 ? 65557 : (uint32_t)a->gesamt;
    if (tail < 22) return 0;
    static uint8_t tb[65557 + 8];
    uint64_t tpos = a->gesamt - tail;
    if (a->lies(a->u, tpos, tb, tail) != (int)tail) return 0;
    int p = -1;
    for (int i = (int)tail - 22; i >= 0; i--) if (tb[i] == 'P' && tb[i + 1] == 'K' && tb[i + 2] == 5 && tb[i + 3] == 6) { p = i; break; }
    if (p < 0) return 0;
    uint64_t total = ar_u16(tb + p + 10), cdsz = ar_u32(tb + p + 12), cdoff = ar_u32(tb + p + 16);
    if ((total == 0xFFFF || cdsz == 0xFFFFFFFFu || cdoff == 0xFFFFFFFFu) && p >= 20 && ar_u32(tb + p - 20) == 0x07064b50u) {
        uint64_t z64 = ar_u64(tb + p - 20 + 8); uint8_t z[56];
        if (a->lies(a->u, z64, z, 56) == 56 && ar_u32(z) == 0x06064b50u) { total = ar_u64(z + 32); cdsz = ar_u64(z + 40); cdoff = ar_u64(z + 48); }
    }
    if (cdoff + cdsz > a->gesamt) { ar_fehler(a, "ZIP-Verzeichnis liegt ausserhalb der Datei (mehrteiliges oder beschaedigtes ZIP)."); return -1; }
    uint64_t pos = cdoff; uint64_t ende = cdoff + cdsz;
    for (uint64_t k = 0; k < total && pos + 46 <= ende; k++) {
        uint8_t h[46];
        if (a->lies(a->u, pos, h, 46) != 46 || ar_u32(h) != 0x02014b50u) { ar_fehler(a, "ZIP-Verzeichnis beschaedigt."); return a->n ? 1 : -1; }
        uint32_t fl = ar_u16(h + 8), me = ar_u16(h + 10), nl = ar_u16(h + 28), el = ar_u16(h + 30), cl = ar_u16(h + 32);
        uint64_t csz = ar_u32(h + 20), usz = ar_u32(h + 24), lho = ar_u32(h + 42);
        uint8_t nb[AR_NAME * 3]; uint32_t rd = nl > sizeof nb ? (uint32_t)sizeof nb : nl;
        if (a->lies(a->u, pos + 46, nb, rd) != (int)rd) break;
        if (el && (usz == 0xFFFFFFFFu || csz == 0xFFFFFFFFu || lho == 0xFFFFFFFFu)) {
            uint8_t ex[512]; uint32_t er = el > sizeof ex ? (uint32_t)sizeof ex : el;
            if (a->lies(a->u, pos + 46 + nl, ex, er) == (int)er) {
                for (uint32_t q = 0; q + 4 <= er; ) {
                    uint32_t id = ar_u16(ex + q), sz = ar_u16(ex + q + 2);
                    if (id == 1) { uint32_t o = q + 4; if (usz == 0xFFFFFFFFu && o + 8 <= er) { usz = ar_u64(ex + o); o += 8; } if (csz == 0xFFFFFFFFu && o + 8 <= er) { csz = ar_u64(ex + o); o += 8; } if (lho == 0xFFFFFFFFu && o + 8 <= er) { lho = ar_u64(ex + o); } }
                    q += 4 + sz;
                }
            }
        }
        char name[AR_NAME]; ar_name_latin1(name, AR_NAME, nb, (int)rd, (fl & 0x800) != 0 || ar_utf8_ok(nb, (int)rd));
        int nn = ar_len(name); int ord = 0; while (nn > 0 && name[nn - 1] == '/') { name[--nn] = 0; ord = 1; }
        int a0 = 0; while (name[a0] == '/') a0++;
        if (nn - a0 > 0) {
            int i = ar_neu(a, name + a0);
            if (i < 0) break;
            struct ar_eintrag* e = &a->e[i]; e->groesse = usz; e->gepackt = csz; e->off = lho; e->crc = ar_u32(h + 16); e->meth = (uint16_t)me; e->flags = (uint16_t)fl; e->ordner = (uint8_t)ord;
        }
        pos += 46 + nl + el + cl;
    }
    a->art = AR_ZIP; ar_scopy(a->info, "ZIP-Archiv", sizeof a->info);
    return 1;
}

/* ───────────── TAR (Zustandsautomat; fuer TAR direkt und fuer TGZ im Strom) ───────────── */
struct ar_tarsm {
    struct ar* a; uint8_t h[512]; uint32_t hn; int phase;      /* 0 Kopf, 1 Sammeln (L/x), 2 Ueberspringen */
    uint64_t rest; uint32_t pad; uint64_t pos; int ende; int erster; int capt; uint8_t cap[8192]; uint32_t cn;
    char lname[AR_NAME]; int have_l; char pname[AR_NAME]; int have_p; uint64_t psize; int have_ps;
};
static inline int ar_tar_gueltig(const uint8_t* h) {
    uint32_t sum = 0; for (int i = 0; i < 512; i++) sum += (i >= 148 && i < 156) ? 32u : h[i];
    uint32_t chk = 0; int i = 148; while (i < 156 && (h[i] == ' ' || h[i] == 0)) i++;
    int got = 0; for (; i < 156 && h[i] >= '0' && h[i] <= '7'; i++) { chk = chk * 8 + (uint32_t)(h[i] - '0'); got = 1; }
    return got && chk == sum && h[0] != 0;
}
static inline uint64_t ar_tar_zahl(const uint8_t* p, int n) {
    if (p[0] & 0x80) { uint64_t v = p[0] & 0x7F; for (int i = 1; i < n; i++) v = (v << 8) | p[i]; return v; }
    uint64_t v = 0; int i = 0; while (i < n && (p[i] == ' ' || p[i] == 0)) i++;
    for (; i < n && p[i] >= '0' && p[i] <= '7'; i++) v = v * 8 + (uint64_t)(p[i] - '0');
    return v;
}
static inline void ar_tar_ende_kapsel(struct ar_tarsm* m) {
    if (m->capt == 'L') { uint32_t n = m->cn; while (n && m->cap[n - 1] == 0) n--; if (n >= AR_NAME) n = AR_NAME - 1; ar_name_latin1(m->lname, AR_NAME, m->cap, (int)n, 1); int l = ar_len(m->lname); (void)l; m->have_l = 1; }
    else if (m->capt == 'x') {
        uint32_t p = 0;
        while (p < m->cn) {
            uint32_t len = 0; uint32_t q = p; while (q < m->cn && m->cap[q] >= '0' && m->cap[q] <= '9') len = len * 10 + (uint32_t)(m->cap[q++] - '0');
            if (!len || p + len > m->cn || q >= m->cn) break;
            q++; const uint8_t* rec = m->cap + q; uint32_t rl = p + len - q; if (rl && rec[rl - 1] == '\n') rl--;
            if (rl > 5 && rec[0] == 'p' && rec[1] == 'a' && rec[2] == 't' && rec[3] == 'h' && rec[4] == '=') { uint32_t n = rl - 5; if (n >= AR_NAME) n = AR_NAME - 1; ar_name_latin1(m->pname, AR_NAME, rec + 5, (int)n, 1); m->have_p = 1; }
            else if (rl > 5 && rec[0] == 's' && rec[1] == 'i' && rec[2] == 'z' && rec[3] == 'e' && rec[4] == '=') { uint64_t v = 0; for (uint32_t i = 5; i < rl && rec[i] >= '0' && rec[i] <= '9'; i++) v = v * 10 + (uint64_t)(rec[i] - '0'); m->psize = v; m->have_ps = 1; }
            p += len;
        }
    }
}
static inline void ar_tar_kopf(struct ar_tarsm* m) {
    const uint8_t* h = m->h;
    int leer = 1; for (int i = 0; i < 512; i++) if (h[i]) { leer = 0; break; }
    if (leer) { m->ende = 1; return; }
    if (!ar_tar_gueltig(h)) { if (m->erster) ar_fehler(m->a, "TAR-Kopf ungueltig."); else ar_fehler(m->a, "TAR-Archiv beschaedigt (Pruefsumme)."); m->ende = 1; return; }
    m->erster = 0;
    uint8_t t = h[156]; uint64_t size = ar_tar_zahl(h + 124, 12);
    if (t == 'L' || t == 'x') { m->capt = t; m->cn = 0; m->phase = 1; m->rest = size; m->pad = (uint32_t)((512 - (size & 511)) & 511); if (size == 0) { m->phase = 0; } return; }
    if (t == 'g' || t == 'K') { m->phase = 2; m->rest = ((size + 511) / 512) * 512; if (!m->rest) m->phase = 0; return; }
    if (m->have_ps) size = m->psize;
    char name[AR_NAME]; name[0] = 0;
    if (m->have_l) ar_scopy(name, m->lname, AR_NAME);
    else if (m->have_p) ar_scopy(name, m->pname, AR_NAME);
    else {
        char nb[AR_NAME]; char pre[160];
        ar_name_latin1(nb, AR_NAME, h, ar_len((const char*)h) > 100 ? 100 : ar_len((const char*)h), 1);
        int ust = (h[257] == 'u' && h[258] == 's' && h[259] == 't' && h[260] == 'a' && h[261] == 'r');
        pre[0] = 0; if (ust && h[345]) { int pl = 0; while (pl < 155 && h[345 + pl]) pl++; ar_name_latin1(pre, sizeof pre, h + 345, pl, 1); }
        if (pre[0]) { ar_scopy(name, pre, AR_NAME); ar_sapp(name, "/", AR_NAME); ar_sapp(name, nb, AR_NAME); } else ar_scopy(name, nb, AR_NAME);
    }
    m->have_l = m->have_p = m->have_ps = 0;
    int nn = ar_len(name); int ord = (t == '5'); while (nn > 0 && name[nn - 1] == '/') { name[--nn] = 0; ord = 1; }
    int a0 = 0; while (name[a0] == '.' && name[a0 + 1] == '/') a0 += 2; while (name[a0] == '/') a0++;
    if (nn - a0 > 0 && !(nn - a0 == 1 && name[a0] == '.')) {
        int i = ar_neu(m->a, name + a0);
        if (i >= 0) {
            struct ar_eintrag* e = &m->a->e[i]; e->ordner = (uint8_t)ord; e->groesse = ord ? 0 : size; e->gepackt = e->groesse; e->off = m->pos;
            e->flags = (t == '1' || t == '2') ? 1 : 0;       /* Verknuepfung: nur gelistet */
            if (e->flags) e->groesse = 0;
        } else m->ende = 1;
    }
    if (ord || t == '1' || t == '2') size = 0;
    m->phase = size ? 2 : 0; m->rest = ((size + 511) / 512) * 512;
}
static inline void ar_tar_fuettern(struct ar_tarsm* m, const uint8_t* d, uint32_t n) {
    while (n && !m->ende) {
        if (m->phase == 0) {
            uint32_t k = 512 - m->hn; if (k > n) k = n;
            ar_cpy(m->h + m->hn, d, k); m->hn += k; d += k; n -= k; m->pos += k;
            if (m->hn == 512) { m->hn = 0; ar_tar_kopf(m); }
        } else if (m->phase == 1) {
            uint64_t k = n < m->rest ? n : m->rest;
            for (uint64_t i = 0; i < k; i++) if (m->cn < sizeof m->cap) m->cap[m->cn++] = d[i];
            d += k; n -= (uint32_t)k; m->rest -= k; m->pos += k;
            if (m->rest == 0) { ar_tar_ende_kapsel(m); m->phase = m->pad ? 2 : 0; m->rest = m->pad; m->capt = 0; }
        } else {
            uint64_t k = n < m->rest ? n : m->rest;
            d += k; n -= (uint32_t)k; m->rest -= k; m->pos += k;
            if (m->rest == 0) m->phase = 0;
        }
    }
}
static inline int ar_tar_oeffnen(struct ar* a, uint64_t start) {      /* direkt aus der Datei, Daten werden uebersprungen */
    static struct ar_tarsm m; uint8_t* z = (uint8_t*)&m; for (uint32_t i = 0; i < sizeof m; i++) z[i] = 0;
    m.a = a; m.erster = 1; uint64_t pos = start;
    while (!m.ende && pos + 512 <= a->gesamt) {
        uint8_t h[512]; if (a->lies(a->u, pos, h, 512) != 512) break;
        m.pos = pos; ar_tar_fuettern(&m, h, 512); pos += 512;
        if (m.ende) break;
        if (m.phase == 2) { pos += m.rest; m.pos = pos; m.rest = 0; m.phase = 0; }
        else if (m.phase == 1) {
            uint64_t need = m.rest; uint8_t buf[4096];
            while (need && !m.ende) { uint32_t k = need > sizeof buf ? (uint32_t)sizeof buf : (uint32_t)need; if (a->lies(a->u, pos, buf, k) != (int)k) { m.ende = 1; break; } ar_tar_fuettern(&m, buf, k); pos += k; need -= k; }
            if (m.phase == 2) { pos += m.rest; m.pos = pos; m.rest = 0; m.phase = 0; }
        }
    }
    a->art = AR_TAR; ar_scopy(a->info, "TAR-Archiv", sizeof a->info);
    return 1;
}

/* ───────────── GZ / TGZ ───────────── */
static int ar_gz_stop512(void* u, const uint8_t* d, uint32_t n) { struct ar_tarsm* m = (struct ar_tarsm*)u; if (m->cn < 512) { uint32_t k = 512 - m->cn; if (k > n) k = n; ar_cpy(m->cap + m->cn, d, k); m->cn += k; } return m->cn >= 512; }
static int ar_gz_tarfeed(void* u, const uint8_t* d, uint32_t n) { struct ar_tarsm* m = (struct ar_tarsm*)u; ar_tar_fuettern(m, d, n); return m->ende; }
static inline int ar_gz_oeffnen(struct ar* a, const char* hint) {
    uint8_t h[10];
    if (a->gesamt < 18 || a->lies(a->u, 0, h, 10) != 10 || h[0] != 0x1F || h[1] != 0x8B || h[2] != 8) return 0;
    uint32_t fl = h[3]; uint64_t p = 10;
    char name[AR_NAME]; name[0] = 0;
    if (fl & 4) { uint8_t x[2]; if (a->lies(a->u, p, x, 2) != 2) return 0; p += 2 + ar_u16(x); }
    if (fl & 8) { int n = 0; uint8_t c; do { if (a->lies(a->u, p++, &c, 1) != 1) return 0; if (n < AR_NAME - 1) name[n++] = (char)c; } while (c); name[n < AR_NAME ? n : AR_NAME - 1] = 0; }
    if (fl & 16) { uint8_t c; do { if (a->lies(a->u, p++, &c, 1) != 1) return 0; } while (c); }
    if (fl & 2) p += 2;
    uint8_t t[8]; if (a->lies(a->u, a->gesamt - 8, t, 8) != 8) return 0;
    a->gz_crc = ar_u32(t); a->gz_isize = ar_u32(t + 4); a->gz_start = p; a->gz_ende = a->gesamt - 8;
    if (!name[0] && hint) { ar_scopy(name, hint, AR_NAME); int l = ar_len(name); if (l > 3 && name[l - 3] == '.' && (name[l - 2] | 32) == 'g' && (name[l - 1] | 32) == 'z') name[l - 3] = 0; else if (l > 4 && (name[l - 4] | 32) == '.' ) { } }
    else if (name[0]) { char n2[AR_NAME]; ar_name_latin1(n2, AR_NAME, (const uint8_t*)name, ar_len(name), 0); ar_scopy(name, n2, AR_NAME); }
    if (!name[0]) ar_scopy(name, "Inhalt", AR_NAME);
    { char* sl = name; for (char* q = name; *q; q++) if (*q == '/' || *q == '\\') sl = q + 1; if (sl != name) { char n2[AR_NAME]; ar_scopy(n2, sl, AR_NAME); ar_scopy(name, n2, AR_NAME); } }
    /* Tar darin? erste 512 Bytes entpacken */
    static struct ar_tarsm m; static struct ar_inf inf;
    { uint8_t* z = (uint8_t*)&m; for (uint32_t i = 0; i < sizeof m; i++) z[i] = 0; }
    ar_inf_start(&inf, a->lies, a->u, p, a->gz_ende, ar_gz_stop512, &m);
    ar_inflate(&inf);
    int ist_tar = (m.cn >= 512 && ar_tar_gueltig(m.cap));
    if (!ist_tar) {
        int i = ar_neu(a, name); if (i < 0) return 0;
        struct ar_eintrag* e = &a->e[i]; e->groesse = a->gz_isize; e->gepackt = a->gz_ende - p; e->crc = a->gz_crc;
        a->art = AR_GZ; ar_scopy(a->info, "GZIP-Datei (eine gepackte Datei; Groesse laut Dateiende, modulo 4 GB)", sizeof a->info);
        return 1;
    }
    { uint8_t* z = (uint8_t*)&m; for (uint32_t i = 0; i < sizeof m; i++) z[i] = 0; }
    m.a = a; m.erster = 1;
    ar_inf_start(&inf, a->lies, a->u, p, a->gz_ende, ar_gz_tarfeed, &m);
    int r = ar_inflate(&inf);
    if (r < 0 && !m.ende) ar_fehler(a, "GZIP-Daten beschaedigt.");
    a->art = AR_TGZ; ar_scopy(a->info, "TAR-Archiv in GZIP (.tar.gz)", sizeof a->info);
    return 1;
}

/* ───────────── ISO 9660 ───────────── */
static inline void ar_iso_name(struct ar* a, char* out, const uint8_t* n, int nl) {
    if (a->joliet) { int o = 0; for (int i = 0; i + 1 < nl && o < AR_NAME - 1; i += 2) { uint32_t cp = ((uint32_t)n[i] << 8) | n[i + 1]; out[o++] = cp < 256 && cp >= 32 ? (char)cp : '_'; } out[o] = 0; }
    else { int o = 0; for (int i = 0; i < nl && o < AR_NAME - 1; i++) { char c = (char)n[i]; if (c == ';') break; out[o++] = c; } out[o] = 0; if (o > 1 && out[o - 1] == '.') out[o - 1] = 0; }
}
static inline void ar_iso_dir(struct ar* a, uint32_t lba, uint32_t size, const char* pfad, int tiefe) {
    if (tiefe >= 11 || a->n >= a->cap) return;
    uint8_t* sb = a->sc[tiefe];
    for (uint32_t off = 0; off < size; off += 2048) {
        if (a->lies(a->u, (uint64_t)lba * 2048 + off, sb, 2048) != 2048) return;
        uint32_t p = 0;
        while (p < 2048) {
            uint32_t rl = sb[p];
            if (rl == 0) break;
            if (p + rl > 2048 || rl < 34) break;
            uint32_t nl = sb[p + 32];
            if (!(nl == 1 && (sb[p + 33] == 0 || sb[p + 33] == 1)) && p + 33 + nl <= 2048) {
                char nm[AR_NAME]; ar_iso_name(a, nm, sb + p + 33, (int)nl);
                if (nm[0]) {
                    char full[AR_NAME]; if (pfad[0]) { ar_scopy(full, pfad, AR_NAME); ar_sapp(full, "/", AR_NAME); ar_sapp(full, nm, AR_NAME); } else ar_scopy(full, nm, AR_NAME);
                    int dir = (sb[p + 25] & 2) != 0; uint32_t ext = ar_u32(sb + p + 2), sz = ar_u32(sb + p + 10);
                    int i = ar_neu(a, full);
                    if (i < 0) return;
                    struct ar_eintrag* e = &a->e[i]; e->ordner = (uint8_t)dir; e->groesse = dir ? 0 : sz; e->gepackt = e->groesse; e->off = (uint64_t)ext * 2048;
                    if (dir) { uint8_t keep[4]; (void)keep; ar_iso_dir(a, ext, sz, full, tiefe + 1); if (a->lies(a->u, (uint64_t)lba * 2048 + off, sb, 2048) != 2048) return; }
                }
            }
            p += rl;
        }
    }
}
static inline int ar_iso_oeffnen(struct ar* a) {
    uint8_t v[2048];
    if (a->gesamt < 17 * 2048 || a->lies(a->u, 16 * 2048, v, 2048) != 2048 || v[0] != 1 || v[1] != 'C' || v[2] != 'D' || v[3] != '0' || v[4] != '0' || v[5] != '1') return 0;
    uint8_t rootrec[34]; ar_cpy(rootrec, v + 156, 34);
    char label[40]; int ln = 0; for (int i = 0; i < 32; i++) label[ln++] = (char)v[40 + i]; while (ln > 0 && label[ln - 1] == ' ') ln--; label[ln] = 0;
    for (uint32_t s = 17; s < 40; s++) {
        uint8_t d[2048]; if (a->lies(a->u, (uint64_t)s * 2048, d, 2048) != 2048) break;
        if (d[0] == 255) break;
        if (d[0] == 2 && d[1] == 'C' && d[2] == 'D' && d[88] == '%' && d[89] == '/' && (d[90] == '@' || d[90] == 'C' || d[90] == 'E')) { ar_cpy(rootrec, d + 156, 34); a->joliet = 1; }
    }
    ar_iso_dir(a, ar_u32(rootrec + 2), ar_u32(rootrec + 10), "", 0);
    a->art = AR_ISO; ar_scopy(a->info, "ISO-9660-Abbild", sizeof a->info);
    if (a->joliet) ar_sapp(a->info, " (Joliet)", sizeof a->info);
    if (ln) { ar_sapp(a->info, ", Name: ", sizeof a->info); ar_sapp(a->info, label, sizeof a->info); }
    return 1;
}

/* ───────────── FAT-Abbilder ───────────── */
static inline int ar_fat_bpb(struct ar* a, uint64_t basis) {
    uint8_t b[512]; if (a->lies(a->u, basis, b, 512) != 512 || b[510] != 0x55 || b[511] != 0xAA) return 0;
    uint32_t bps = ar_u16(b + 11), spc = b[13], rsv = ar_u16(b + 14), nfat = b[16], rootent = ar_u16(b + 17);
    uint32_t tot = ar_u16(b + 19) ? ar_u16(b + 19) : ar_u32(b + 32), fatsz = ar_u16(b + 22) ? ar_u16(b + 22) : ar_u32(b + 36);
    if (bps < 512 || bps > 4096 || (bps & (bps - 1)) || !spc || (spc & (spc - 1)) || spc > 128 || !rsv || nfat < 1 || nfat > 2 || !fatsz || !tot) return 0;
    uint32_t rootsecs = (rootent * 32 + bps - 1) / bps;
    uint32_t data = rsv + nfat * fatsz + rootsecs;
    if (tot < data) return 0;
    uint32_t ncl = (tot - data) / spc;
    a->fat_basis = basis; a->bps = bps; a->spc = spc; a->rsv = rsv; a->nfat = nfat; a->rootent = rootent; a->fatsz = fatsz; a->tot = tot;
    a->nclus = ncl; a->datastart_sec = data; a->rootsec = rsv + nfat * fatsz;
    a->fattyp = ncl < 4085 ? 12 : ncl < 65525 ? 16 : 32;
    a->rootclus = a->fattyp == 32 ? ar_u32(b + 44) : 0;
    if (a->fattyp == 32 && (rootent != 0 || a->rootclus < 2)) return 0;
    if (a->fattyp != 32 && rootent == 0) return 0;
    return 1;
}
static inline uint32_t ar_fat_next(struct ar* a, uint32_t c) {
    uint8_t t[4] = { 0, 0, 0, 0 }; uint64_t base = a->fat_basis + (uint64_t)a->rsv * a->bps;
    if (a->fattyp == 32) { if (a->lies(a->u, base + (uint64_t)c * 4, t, 4) != 4) return 0x0FFFFFFF; return ar_u32(t) & 0x0FFFFFFF; }
    if (a->fattyp == 16) { if (a->lies(a->u, base + (uint64_t)c * 2, t, 2) != 2) return 0xFFFF; return ar_u16(t); }
    if (a->lies(a->u, base + (uint64_t)c + c / 2, t, 2) != 2) return 0xFFF;
    uint32_t v = ar_u16(t); return (c & 1) ? v >> 4 : v & 0xFFF;
}
static inline int ar_fat_ende(struct ar* a, uint32_t c) { return c < 2 || c >= (a->fattyp == 32 ? 0x0FFFFFF8u : a->fattyp == 16 ? 0xFFF8u : 0xFF8u); }
static inline uint64_t ar_fat_cl_off(struct ar* a, uint32_t c) { return a->fat_basis + ((uint64_t)a->datastart_sec + (uint64_t)(c - 2) * a->spc) * a->bps; }
static inline void ar_fat_dir(struct ar* a, uint32_t clus, const char* pfad, int tiefe) {
    if (tiefe >= 10 || a->n >= a->cap) return;
    uint8_t* sb = a->sc[tiefe];
    uint16_t lfn[260]; int lfn_n = 0;
    uint32_t c = clus; uint32_t sec_i = 0; uint32_t guard = 0;
    uint32_t root_secs = (a->rootent * 32 + a->bps - 1) / a->bps;
    for (;;) {
        uint64_t off;
        if (clus == 0) { if (sec_i >= root_secs) return; off = a->fat_basis + ((uint64_t)a->rootsec + sec_i) * a->bps; }
        else { if (ar_fat_ende(a, c) || ++guard > a->nclus + 2) return; off = ar_fat_cl_off(a, c) + (uint64_t)sec_i * a->bps; }
        if (a->lies(a->u, off, sb, a->bps) != (int)a->bps) return;
        for (uint32_t p = 0; p + 32 <= a->bps; p += 32) {
            const uint8_t* d = sb + p;
            if (d[0] == 0) return;
            if (d[0] == 0xE5) { lfn_n = 0; continue; }
            uint8_t at = d[11];
            if (at == 0x0F) {
                uint32_t ord = d[0]; if (ord & 0x40) { lfn_n = 0; for (int i = 0; i < 260; i++) lfn[i] = 0; }
                uint32_t idx = ((ord & 0x3F) - 1) * 13;
                static const uint8_t pos[13] = { 1,3,5,7,9,14,16,18,20,22,24,28,30 };
                if (idx + 13 <= 260) { for (int i = 0; i < 13; i++) lfn[idx + i] = (uint16_t)ar_u16(d + pos[i]); if (idx + 13 > (uint32_t)lfn_n) lfn_n = (int)idx + 13; }
                continue;
            }
            if (at & 0x08) { lfn_n = 0; continue; }
            char nm[AR_NAME]; int o = 0;
            if (lfn_n > 0) { for (int i = 0; i < lfn_n && lfn[i] && lfn[i] != 0xFFFF && o < AR_NAME - 1; i++) nm[o++] = lfn[i] < 256 && lfn[i] >= 32 ? (char)lfn[i] : '_'; nm[o] = 0; }
            else {
                int bl = 8; while (bl > 0 && d[bl - 1] == ' ') bl--;
                for (int i = 0; i < bl; i++) { char ch = (char)d[i]; if ((d[12] & 8) && ch >= 'A' && ch <= 'Z') ch = (char)(ch + 32); nm[o++] = ch; }
                int el = 3; while (el > 0 && d[8 + el - 1] == ' ') el--;
                if (el) { nm[o++] = '.'; for (int i = 0; i < el; i++) { char ch = (char)d[8 + i]; if ((d[12] & 16) && ch >= 'A' && ch <= 'Z') ch = (char)(ch + 32); nm[o++] = ch; } }
                nm[o] = 0;
            }
            lfn_n = 0;
            if (!nm[0] || (nm[0] == '.' && (nm[1] == 0 || (nm[1] == '.' && nm[2] == 0)))) continue;
            char full[AR_NAME]; if (pfad[0]) { ar_scopy(full, pfad, AR_NAME); ar_sapp(full, "/", AR_NAME); ar_sapp(full, nm, AR_NAME); } else ar_scopy(full, nm, AR_NAME);
            uint32_t cl = ((uint32_t)ar_u16(d + 20) << 16) | ar_u16(d + 26); if (a->fattyp != 32) cl &= 0xFFFF;
            int dir = (at & 0x10) != 0;
            int i = ar_neu(a, full); if (i < 0) return;
            struct ar_eintrag* e = &a->e[i]; e->ordner = (uint8_t)dir; e->groesse = dir ? 0 : ar_u32(d + 28); e->gepackt = e->groesse; e->off = cl;
            if (dir && cl >= 2) { ar_fat_dir(a, cl, full, tiefe + 1); if (clus == 0) { if (a->lies(a->u, off, sb, a->bps) != (int)a->bps) return; } else if (a->lies(a->u, off, sb, a->bps) != (int)a->bps) return; }
        }
        sec_i++;
        if (clus != 0 && sec_i >= a->spc) { sec_i = 0; c = ar_fat_next(a, c); }
    }
}
static inline int ar_fat_oeffnen(struct ar* a) {
    uint64_t basis = 0;
    if (!ar_fat_bpb(a, 0)) {
        uint8_t m[512]; int ok = 0;
        if (a->gesamt >= 512 && a->lies(a->u, 0, m, 512) == 512 && m[510] == 0x55 && m[511] == 0xAA) {
            for (int i = 0; i < 4 && !ok; i++) {
                const uint8_t* pe = m + 446 + i * 16; uint8_t ty = pe[4];
                if (ty == 1 || ty == 4 || ty == 6 || ty == 0xB || ty == 0xC || ty == 0xE || ty == 0x14 || ty == 0x16) { basis = (uint64_t)ar_u32(pe + 8) * 512; if (ar_fat_bpb(a, basis)) ok = 1; }
            }
        }
        if (!ok) return 0;
    }
    ar_fat_dir(a, a->fattyp == 32 ? a->rootclus : 0, "", 0);
    a->art = AR_FAT; ar_scopy(a->info, "FAT", sizeof a->info);
    { char z[12]; z[0] = 0; ar_zahl(z, (uint64_t)a->fattyp, 12); ar_sapp(a->info, z, sizeof a->info); ar_sapp(a->info, "-Abbild", sizeof a->info); }
    return 1;
}

static struct ar_inf ar_inf_g;
/* ───────────── 7z ───────────── */
/* LZMA, LZMA2, Kopie, Deflate und der x86-BCJ-Filter; auch solide Archive und LZMA-gepackte Verzeichnisse.
 * Nicht: AES, PPMd, BZip2, BCJ2 und andere Filter. Das Woerterbuch liegt in einem Speicher, den das Programm vorher mit
 * ar7_speicher() uebergibt (Groesse = Obergrenze fuer Woerterbuch bzw. Ordnergroesse, was kleiner ist). */
#define AR7_MAXF 20000
#define AR7_HDR_IN  (2u << 20)
#define AR7_HDR_OUT (4u << 20)
struct ar7_coder { uint32_t id; uint8_t plen, props[8]; uint64_t usz; };
struct ar7_folder { uint8_t nc; struct ar7_coder c[2]; uint64_t pack_pos, pack_size, usz; uint32_t crc; uint8_t crc_ok; };
static int ar7_nf; static uint64_t ar7_packpos0; static uint32_t ar7_npack, ar7_nss;
/* Bytestrom aus der Datei */
struct ar7_in { ar_lies_fn lies; void* u; uint64_t pos, ende; uint8_t b[4096]; uint32_t n, p; int err; };
static inline uint8_t ar7_ib(struct ar7_in* r) {
    if (r->p >= r->n) {
        uint64_t rest = r->ende > r->pos ? r->ende - r->pos : 0; if (!rest) { r->err = 1; return 0; }
        uint32_t k = rest > sizeof r->b ? (uint32_t)sizeof r->b : (uint32_t)rest; int q = r->lies(r->u, r->pos, r->b, k);
        if (q <= 0) { r->err = 1; return 0; } r->pos += (uint64_t)q; r->n = (uint32_t)q; r->p = 0;
    }
    return r->b[r->p++];
}
static inline uint64_t ar7_iabs(struct ar7_in* r) { return r->pos - (r->n - r->p); }
static inline void ar7_iseek(struct ar7_in* r, uint64_t a) { r->pos = a; r->n = r->p = 0; }

/* x86-BCJ (Rueckrichtung) */
static inline uint32_t ar7_x86(uint8_t* data, uint32_t size, uint32_t ip, uint32_t* state) {
    static const uint8_t allowed[8] = { 1, 1, 1, 0, 1, 0, 0, 0 }, bitnum[8] = { 0, 1, 2, 2, 3, 3, 3, 3 };
    uint32_t pos = 0, prevPosT; uint32_t prevMask = *state & 7;
    if (size < 5) return 0;
    ip += 5; prevPosT = (uint32_t)0 - 1;
    for (;;) {
        uint8_t* p = data + pos; uint8_t* limit = data + size - 4;
        for (; p < limit; p++) if ((*p & 0xFE) == 0xE8) break;
        pos = (uint32_t)(p - data);
        if (p >= limit) break;
        prevPosT = pos - prevPosT;
        if (prevPosT > 3) prevMask = 0;
        else {
            prevMask = (prevMask << ((int)prevPosT - 1)) & 7;
            if (prevMask != 0) {
                uint8_t b = p[4 - bitnum[prevMask]];
                if (!allowed[prevMask] || b == 0 || b == 0xFF) { prevPosT = pos; prevMask = ((prevMask << 1) & 7) | 1; pos++; continue; }
            }
        }
        prevPosT = pos;
        if (p[4] == 0 || p[4] == 0xFF) {
            uint32_t src = ((uint32_t)p[4] << 24) | ((uint32_t)p[3] << 16) | ((uint32_t)p[2] << 8) | p[1], dest;
            for (;;) {
                dest = src - (ip + pos);
                if (prevMask == 0) break;
                int index = bitnum[prevMask] * 8; uint8_t b = (uint8_t)(dest >> (24 - index));
                if (!(b == 0 || b == 0xFF)) break;
                src = dest ^ ((1u << (32 - index)) - 1);
            }
            p[4] = (uint8_t)(~(((dest >> 24) & 1) - 1)); p[3] = (uint8_t)(dest >> 16); p[2] = (uint8_t)(dest >> 8); p[1] = (uint8_t)dest;
            pos += 5;
        } else { prevMask = ((prevMask << 1) & 7) | 1; pos++; }
    }
    prevPosT = pos - prevPosT;
    *state = (prevPosT > 3) ? 0 : ((prevMask << ((int)prevPosT - 1)) & 7);
    return pos;
}

/* Ausgabekette: Dekoder -> (BCJ) -> Verbraucher */
struct ar7_pipe { ar_schreib_fn cb; void* cu; int bcj; uint8_t bb[65536 + 8]; uint32_t bn; uint32_t st; uint32_t ip; int abbr; uint64_t out; };
static int ar7_emit(void* u, const uint8_t* d, uint32_t n) {
    struct ar7_pipe* p = (struct ar7_pipe*)u;
    if (p->abbr) return 1;
    p->out += n;
    if (!p->bcj) { if (p->cb(p->cu, d, n)) { p->abbr = 1; return 1; } return 0; }
    while (n) {
        uint32_t k = 65536 - p->bn; if (k > n) k = n;
        ar_cpy(p->bb + p->bn, d, k); p->bn += k; d += k; n -= k;
        if (p->bn == 65536) {
            uint32_t done = ar7_x86(p->bb, p->bn, p->ip, &p->st); p->ip += done;
            if (done && p->cb(p->cu, p->bb, done)) { p->abbr = 1; return 1; }
            for (uint32_t i = done; i < p->bn; i++) p->bb[i - done] = p->bb[i];
            p->bn -= done;
        }
    }
    return 0;
}
static int ar7_emit_ende(struct ar7_pipe* p) {
    if (!p->bcj || p->abbr || !p->bn) return p->abbr;
    uint32_t done = ar7_x86(p->bb, p->bn, p->ip, &p->st); (void)done;
    if (p->cb(p->cu, p->bb, p->bn)) p->abbr = 1;
    p->bn = 0; return p->abbr;
}

/* LZMA */
#define L7_ISM 0
#define L7_ISR 192
#define L7_G0 204
#define L7_G1 216
#define L7_G2 228
#define L7_R0L 240
#define L7_SLOT 432
#define L7_SPEC 688
#define L7_ALIGN 803
#define L7_LEN 819
#define L7_REPLEN 1333
#define L7_LIT 1847
#define L7_LENSZ 514
struct ar7_lz {
    uint16_t P[L7_LIT + (0x300u << 8)];
    struct ar7_in* in; uint32_t range, code;
    uint8_t* win; uint64_t wsize, wpos, fl, total, prod; struct ar7_pipe* out;
    uint32_t state, rep[4]; int lc, lp, pb; int err, abort;
};
/* Alle grossen Tabellen liegen in EINEM Block, den das Programm per ar7_speicher() uebergibt (Tabellen, Verzeichnispuffer, Woerterbuch). */
struct ar7_mem {
    struct ar7_folder f[AR7_MAXF]; uint64_t ps[AR7_MAXF], ss[AR7_MAXF]; uint32_t nsub[AR7_MAXF], sc[AR7_MAXF], dc[AR7_MAXF], fc[AR7_MAXF];
    uint8_t scok[AR7_MAXF], dk[AR7_MAXF], fk[AR7_MAXF], def[AR7_MAXF], emptyS[AR7_MAXF + 8], emptyF[AR7_MAXF + 8], tmp[AR7_MAXF + 8], sel2[AR7_MAXF];
    int fmin[AR7_MAXF], fmax[AR7_MAXF], flast[AR7_MAXF];
    struct ar7_lz lz;
};
static struct ar7_mem* ar7m; static uint8_t *ar7_hin, *ar7_hout; static uint8_t* ar7_win; static uint64_t ar7_wincap;
#define ar7_f (ar7m->f)
#define ar7_ps (ar7m->ps)
#define ar7_ss (ar7m->ss)
#define ar7_sc (ar7m->sc)
#define ar7_scok (ar7m->scok)
#define ar7_nsub (ar7m->nsub)
#define AR7_MIN_BYTES ((uint64_t)sizeof(struct ar7_mem) + AR7_HDR_IN + AR7_HDR_OUT + (1u << 20))
static inline void ar7_speicher(void* p, uint64_t bytes) {
    ar7m = 0; ar7_hin = ar7_hout = ar7_win = 0; ar7_wincap = 0;
    if (!p || bytes < AR7_MIN_BYTES) return;
    ar7m = (struct ar7_mem*)p; ar7_hin = (uint8_t*)p + ((sizeof(struct ar7_mem) + 4095) & ~4095ull); ar7_hout = ar7_hin + AR7_HDR_IN; ar7_win = ar7_hout + AR7_HDR_OUT;
    ar7_wincap = bytes - (uint64_t)(ar7_win - (uint8_t*)p);
}
static inline void l7_flush(struct ar7_lz* z, uint64_t bis) { if (bis > z->fl && !z->abort) { if (ar7_emit(z->out, z->win + z->fl, (uint32_t)(bis - z->fl))) z->abort = 1; } z->fl = bis; }
static inline void l7_put(struct ar7_lz* z, uint8_t b) {
    z->win[z->wpos++] = b; z->total++; z->prod++;
    if (z->wpos == z->wsize) { l7_flush(z, z->wsize); z->wpos = 0; z->fl = 0; }
}
static inline void l7_norm(struct ar7_lz* z) { if (z->range < (1u << 24)) { z->range <<= 8; z->code = (z->code << 8) | ar7_ib(z->in); } }
static inline uint32_t l7_bit(struct ar7_lz* z, uint16_t* p) {
    uint32_t bound = (z->range >> 11) * *p, b;
    if (z->code < bound) { z->range = bound; *p = (uint16_t)(*p + ((2048 - *p) >> 5)); b = 0; }
    else { z->range -= bound; z->code -= bound; *p = (uint16_t)(*p - (*p >> 5)); b = 1; }
    l7_norm(z); return b;
}
static inline uint32_t l7_direct(struct ar7_lz* z, int n) {
    uint32_t r = 0;
    while (n--) { z->range >>= 1; z->code -= z->range; uint32_t t = 0 - (z->code >> 31); z->code += z->range & t; if (z->code == z->range) z->err = 1; l7_norm(z); r = (r << 1) + t + 1; }
    return r;
}
static inline uint32_t l7_tree(struct ar7_lz* z, uint16_t* p, int n) { uint32_t m = 1; for (int i = 0; i < n; i++) m = (m << 1) + l7_bit(z, p + m); return m - (1u << n); }
static inline uint32_t l7_rtree(struct ar7_lz* z, uint16_t* p, int n) { uint32_t m = 1, s = 0; for (int i = 0; i < n; i++) { uint32_t b = l7_bit(z, p + m); m = (m << 1) + b; s |= b << i; } return s; }
static inline uint32_t l7_len(struct ar7_lz* z, uint16_t* p, uint32_t ps) {
    if (!l7_bit(z, p)) return l7_tree(z, p + 2 + (ps << 3), 3);
    if (!l7_bit(z, p + 1)) return 8 + l7_tree(z, p + 130 + (ps << 3), 3);
    return 16 + l7_tree(z, p + 258, 8);
}
static inline void l7_init_probs(struct ar7_lz* z) {
    uint32_t n = L7_LIT + (0x300u << (z->lc + z->lp)); for (uint32_t i = 0; i < n; i++) z->P[i] = 1024;
    z->state = 0; z->rep[0] = z->rep[1] = z->rep[2] = z->rep[3] = 0;
}
static inline int l7_rc_init(struct ar7_lz* z) {
    uint8_t b0 = ar7_ib(z->in); z->range = 0xFFFFFFFFu; z->code = 0;
    for (int i = 0; i < 4; i++) z->code = (z->code << 8) | ar7_ib(z->in);
    return (b0 != 0 || z->in->err) ? -1 : 0;
}
/* bis prod == limit; 0 ok, 1 Endmarke, -1 Fehler, -2 Abbruch des Verbrauchers */
static int l7_decode(struct ar7_lz* z, uint64_t limit) {
    uint16_t* P = z->P; uint32_t pbm = (1u << z->pb) - 1, lpm = (1u << z->lp) - 1;
    while (z->prod < limit) {
        if (z->in->err || z->err) return -1;
        if (z->abort) return -2;
        if (z->wpos - z->fl >= 65536) l7_flush(z, z->wpos);
        uint32_t ps = (uint32_t)z->total & pbm; uint32_t st = z->state;
        if (!l7_bit(z, P + L7_ISM + (st << 4) + ps)) {
            uint8_t prev = z->total ? z->win[z->wpos ? z->wpos - 1 : z->wsize - 1] : 0;
            uint16_t* pr = P + L7_LIT + 0x300u * ((((uint32_t)z->total & lpm) << z->lc) + (uint32_t)(prev >> (8 - z->lc)));
            uint32_t sym = 1;
            if (st >= 7) {
                uint64_t d = (uint64_t)z->rep[0] + 1; if (d > z->total || d > z->wsize) return -1;
                uint32_t mb = z->win[z->wpos >= d ? z->wpos - d : z->wpos + z->wsize - d];
                do { uint32_t mbit = (mb >> 7) & 1; mb <<= 1; uint32_t bit = l7_bit(z, pr + ((1 + mbit) << 8) + sym); sym = (sym << 1) | bit; if (mbit != bit) break; } while (sym < 0x100);
            }
            while (sym < 0x100) sym = (sym << 1) | l7_bit(z, pr + sym);
            l7_put(z, (uint8_t)sym);
            z->state = st < 4 ? 0 : st < 10 ? st - 3 : st - 6;
            continue;
        }
        uint32_t len;
        if (!l7_bit(z, P + L7_ISR + st)) {
            z->rep[3] = z->rep[2]; z->rep[2] = z->rep[1]; z->rep[1] = z->rep[0];
            len = l7_len(z, P + L7_LEN, ps); z->state = st < 7 ? 7 : 10;
            uint32_t ls = len < 4 ? len : 3; uint32_t slot = l7_tree(z, P + L7_SLOT + (ls << 6), 6); uint32_t dist;
            if (slot < 4) dist = slot;
            else {
                int nd = (int)(slot >> 1) - 1; dist = (2 | (slot & 1)) << nd;
                if (slot < 14) dist += l7_rtree(z, P + L7_SPEC + dist - slot, nd);
                else { dist += l7_direct(z, nd - 4) << 4; dist += l7_rtree(z, P + L7_ALIGN, 4); }
            }
            z->rep[0] = dist;
            if (dist == 0xFFFFFFFFu) return 1;
        } else {
            if (!z->total) return -1;
            if (!l7_bit(z, P + L7_G0 + st)) {
                if (!l7_bit(z, P + L7_R0L + (st << 4) + ps)) {
                    z->state = st < 7 ? 9 : 11;
                    uint64_t d = (uint64_t)z->rep[0] + 1; if (d > z->total || d > z->wsize) return -1;
                    l7_put(z, z->win[z->wpos >= d ? z->wpos - d : z->wpos + z->wsize - d]);
                    continue;
                }
            } else {
                uint32_t dist;
                if (!l7_bit(z, P + L7_G1 + st)) dist = z->rep[1];
                else { if (!l7_bit(z, P + L7_G2 + st)) dist = z->rep[2]; else { dist = z->rep[3]; z->rep[3] = z->rep[2]; } z->rep[2] = z->rep[1]; }
                z->rep[1] = z->rep[0]; z->rep[0] = dist;
            }
            len = l7_len(z, P + L7_REPLEN, ps); z->state = st < 7 ? 8 : 11;
        }
        len += 2;
        uint64_t d = (uint64_t)z->rep[0] + 1; if (d > z->total || d > z->wsize) return -1;
        uint64_t rest = limit - z->prod; if (len > rest) len = (uint32_t)rest;
        while (len--) { l7_put(z, z->win[z->wpos >= d ? z->wpos - d : z->wpos + z->wsize - d]); }
    }
    return z->abort ? -2 : 0;
}
static int l7_props(struct ar7_lz* z, uint8_t d) {
    if (d >= 225) return -1; z->lc = d % 9; d = (uint8_t)(d / 9); z->lp = d % 5; z->pb = d / 5;
    return (z->lc + z->lp > 8) ? -1 : 0;
}
/* Dekodiert den ganzen Ordner (alle Verfahren) in die Kette. 0 ok, -1 Fehler, -2 Verbraucher hat abgebrochen */
static int ar7_run(struct ar* a, int fi, ar_schreib_fn cb, void* cu) {
    struct ar7_folder* f = &ar7_f[fi];
    static struct ar7_pipe pipe; static struct ar7_in in;
    uint8_t* z8 = (uint8_t*)&pipe; for (uint32_t i = 0; i < 64; i++) z8[i] = 0;    /* nur den Kopf; bb muss nicht genullt werden */
    pipe.cb = cb; pipe.cu = cu; pipe.bcj = 0; pipe.bn = 0; pipe.st = 0; pipe.ip = 0; pipe.abbr = 0; pipe.out = 0;
    in.lies = a->lies; in.u = a->u; in.pos = f->pack_pos; in.ende = f->pack_pos + f->pack_size; in.n = in.p = 0; in.err = 0;
    if (f->pack_pos + f->pack_size > a->gesamt) { ar_fehler(a, "7z-Daten reichen ueber das Dateiende (abgeschnitten?)."); return -1; }
    struct ar7_coder* c0 = &f->c[0];
    if (f->nc == 2) { if (f->c[1].id == 0x03030103u || f->c[1].id == 0x04) pipe.bcj = 1; else { ar_fehler(a, "7z-Filter wird nicht unterstuetzt (nur x86-BCJ)."); return -1; } }
    int r = 0; uint64_t want = c0->usz;
    if (c0->id == 0x00) {
        uint8_t buf[4096]; uint64_t left = want;
        while (left) { uint32_t k = left > sizeof buf ? sizeof buf : (uint32_t)left; for (uint32_t i = 0; i < k; i++) buf[i] = ar7_ib(&in); if (in.err) { r = -1; break; } if (ar7_emit(&pipe, buf, k)) { r = -2; break; } left -= k; }
    } else if (c0->id == 0x040108u) {
        ar_inf_start(&ar_inf_g, a->lies, a->u, f->pack_pos, f->pack_pos + f->pack_size, ar7_emit, &pipe);
        int q = ar_inflate(&ar_inf_g); if (pipe.abbr) r = -2; else if (q < 0 || ar_inf_g.err) r = -1;
    } else if (c0->id == 0x030101u || c0->id == 0x21) {
        struct ar7_lz* z = &ar7m->lz; uint8_t* zz = (uint8_t*)&z->in; (void)zz;
        uint64_t dict;
        if (c0->id == 0x030101u) { if (c0->plen < 5) { ar_fehler(a, "7z-LZMA-Eigenschaften fehlen."); return -1; } dict = ar_u32(c0->props + 1); }
        else { uint8_t p = c0->plen ? c0->props[0] : 255; if (p > 40) { ar_fehler(a, "7z-LZMA2-Eigenschaften ungueltig."); return -1; } dict = p == 40 ? 0xFFFFFFFFull : (uint64_t)(2 | (p & 1)) << (p / 2 + 11); }
        uint64_t ws = dict < want ? dict : want; if (ws < 4096) ws = 4096;
        if (!ar7_win || ws > ar7_wincap) { ar_fehler(a, ar7_win ? "7z: Woerterbuch/Ordner zu gross fuer den verfuegbaren Speicher." : "7z: kein Speicher fuer das Woerterbuch."); return -1; }
        z->in = &in; z->win = ar7_win; z->wsize = ws; z->wpos = 0; z->fl = 0; z->total = 0; z->prod = 0; z->out = &pipe; z->err = 0; z->abort = 0;
        if (c0->id == 0x030101u) {
            if (l7_props(z, c0->props[0])) { ar_fehler(a, "7z-LZMA-Eigenschaften ungueltig."); return -1; }
            l7_init_probs(z); if (l7_rc_init(z)) { ar_fehler(a, "7z-LZMA-Daten beschaedigt."); return -1; }
            int q = l7_decode(z, want); l7_flush(z, z->wpos);
            r = q == -2 || z->abort ? -2 : (q < 0 ? -1 : 0);
        } else {
            int have_props = 0, need_dict = 1;
            for (;;) {
                uint8_t c = ar7_ib(&in); if (in.err) { r = -1; break; }
                if (c == 0) break;
                if (c < 0x80) {
                    if (c > 2) { r = -1; break; }
                    if (c == 1) { z->total = 0; need_dict = 0; } else if (need_dict) { r = -1; break; }
                    uint32_t sz = ((uint32_t)ar7_ib(&in) << 8); sz |= ar7_ib(&in); sz += 1;
                    for (uint32_t i = 0; i < sz && !in.err && !z->abort; i++) { if (z->wpos - z->fl >= 65536) l7_flush(z, z->wpos); l7_put(z, ar7_ib(&in)); }
                    if (in.err) { r = -1; break; } if (z->abort) { r = -2; break; }
                    continue;
                }
                uint64_t unp = ((uint64_t)(c & 0x1F) << 16); unp |= (uint64_t)ar7_ib(&in) << 8; unp |= ar7_ib(&in); unp += 1;
                uint64_t pk = ((uint64_t)ar7_ib(&in) << 8); pk |= ar7_ib(&in); pk += 1;
                int mode = (c >> 5) & 3;
                if (mode == 3) { z->total = 0; need_dict = 0; }
                if (need_dict) { r = -1; break; }
                if (mode >= 2) { uint8_t d = ar7_ib(&in); if (l7_props(z, d) || z->lc + z->lp > 4) { r = -1; break; } have_props = 1; }
                if (!have_props) { r = -1; break; }
                if (mode >= 1) l7_init_probs(z);
                uint64_t cstart = ar7_iabs(&in);
                if (l7_rc_init(z)) { r = -1; break; }
                z->prod = 0; int q = l7_decode(z, unp);
                if (q == -2) { r = -2; break; } if (q != 0) { r = -1; break; }
                ar7_iseek(&in, cstart + pk);
            }
            l7_flush(z, z->wpos); if (z->abort) r = -2;
        }
        if (r == -2 && !pipe.abbr) r = -1;
    } else if (c0->id == 0x06F10701u) { ar_fehler(a, "Verschluesselte 7z-Archive (AES) werden nicht unterstuetzt."); return -1; }
    else if (c0->id == 0x030401u) { ar_fehler(a, "7z mit PPMd wird nicht unterstuetzt (unterstuetzt: LZMA, LZMA2, Deflate, Kopie)."); return -1; }
    else if (c0->id == 0x040202u) { ar_fehler(a, "7z mit BZip2 wird nicht unterstuetzt (unterstuetzt: LZMA, LZMA2, Deflate, Kopie)."); return -1; }
    else { ar_fehler(a, "7z-Packverfahren wird nicht unterstuetzt (unterstuetzt: LZMA, LZMA2, Deflate, Kopie)."); return -1; }
    if (r == 0) { if (ar7_emit_ende(&pipe)) r = -2; }
    if (r == -2) return -2;
    if (r == 0 && pipe.out < f->usz) r = -1;
    if (r < 0) ar_fehler(a, "7z-Daten beschaedigt oder abgeschnitten.");
    return r;
}

static int ar7_hdr_cb(void* u, const uint8_t* d, uint32_t n) { struct { uint8_t* d; uint32_t n; }* h = (void*)u; if (h->n + n > AR7_HDR_OUT) return 1; ar_cpy(h->d + h->n, d, n); h->n += n; return 0; }
/* Kopf lesen */
struct ar7_m { const uint8_t* p; uint32_t n, i; int err; };
static inline uint8_t m7_b(struct ar7_m* m) { if (m->i >= m->n) { m->err = 1; return 0; } return m->p[m->i++]; }
static inline uint64_t m7_num(struct ar7_m* m) {
    uint8_t f = m7_b(m), mask = 0x80; uint64_t v = 0;
    for (int i = 0; i < 8; i++) { if ((f & mask) == 0) { v += (uint64_t)(f & (mask - 1)) << (8 * i); return v; } v |= (uint64_t)m7_b(m) << (8 * i); mask >>= 1; }
    return v;
}
static inline uint32_t m7_u32(struct ar7_m* m) { uint32_t v = 0; for (int i = 0; i < 4; i++) v |= (uint32_t)m7_b(m) << (8 * i); return v; }
static inline void m7_skip(struct ar7_m* m, uint64_t n) { if (n > m->n - m->i) { m->err = 1; m->i = m->n; } else m->i += (uint32_t)n; }
/* Bitvektor (MSB zuerst) in out[0..n) */
static void m7_bits(struct ar7_m* m, uint8_t* out, uint32_t n) { uint8_t b = 0, mask = 0; for (uint32_t i = 0; i < n; i++) { if (!mask) { b = m7_b(m); mask = 0x80; } out[i] = (b & mask) != 0; mask >>= 1; } }
static void m7_digests(struct ar7_m* m, uint32_t n, uint32_t* crc, uint8_t* ok) {
    uint8_t all = m7_b(m); uint8_t* def = ar7m->def; if (n > AR7_MAXF) { m->err = 1; return; }
    if (all) for (uint32_t i = 0; i < n; i++) def[i] = 1; else m7_bits(m, def, n);
    for (uint32_t i = 0; i < n; i++) { ok[i] = 0; if (def[i]) { crc[i] = m7_u32(m); ok[i] = 1; } }
}
static int m7_streams(struct ar* a, struct ar7_m* m) {
    ar7_nf = 0; ar7_npack = 0; ar7_nss = 0; ar7_packpos0 = 0;
    uint64_t id = m7_num(m);
    if (id == 6) {
        ar7_packpos0 = m7_num(m); uint64_t n = m7_num(m); if (n > AR7_MAXF) { ar_fehler(a, "7z: zu viele Pakete."); return -1; } ar7_npack = (uint32_t)n;
        for (;;) { id = m7_num(m); if (id == 0 || m->err) break; if (id == 9) { for (uint32_t i = 0; i < ar7_npack; i++) ar7_ps[i] = m7_num(m); } else if (id == 0xA) { m7_digests(m, ar7_npack, ar7m->dc, ar7m->dk); } else m7_skip(m, m7_num(m)); }
        id = m7_num(m);
    }
    if (id == 7) {
        if (m7_num(m) != 0xB) { ar_fehler(a, "7z-Kopf ungueltig."); return -1; }
        uint64_t nf = m7_num(m); if (nf > AR7_MAXF) { ar_fehler(a, "7z: zu viele Ordner."); return -1; } ar7_nf = (int)nf;
        if (m7_b(m)) { ar_fehler(a, "7z: externe Koepfe werden nicht unterstuetzt."); return -1; }
        uint64_t pp = 32 + ar7_packpos0;
        for (int fi = 0; fi < ar7_nf; fi++) {
            struct ar7_folder* f = &ar7_f[fi]; uint8_t* zf = (uint8_t*)f; for (uint32_t i = 0; i < sizeof *f; i++) zf[i] = 0;
            uint64_t nc = m7_num(m); if (nc < 1 || nc > 2) { ar_fehler(a, nc > 2 ? "7z: Ordner mit mehr als 2 Verfahren (z. B. BCJ2) werden nicht unterstuetzt." : "7z-Kopf ungueltig."); return -1; }
            struct ar7_coder cc[2]; uint64_t tin = 0, tout = 0;
            for (uint32_t k = 0; k < nc; k++) {
                uint8_t fl = m7_b(m); uint32_t idl = fl & 15; uint32_t id32 = 0; if (idl > 4) { ar_fehler(a, "7z-Verfahrenskennung wird nicht unterstuetzt."); return -1; }
                for (uint32_t q = 0; q < idl; q++) id32 = (id32 << 8) | m7_b(m);
                uint64_t ni = 1, no = 1; if (fl & 0x10) { ni = m7_num(m); no = m7_num(m); }
                if (ni != 1 || no != 1) { ar_fehler(a, "7z: Verfahren mit mehreren Stroemen (z. B. BCJ2) werden nicht unterstuetzt."); return -1; }
                cc[k].id = id32; cc[k].plen = 0; cc[k].usz = 0;
                if (fl & 0x20) { uint64_t pl = m7_num(m); for (uint64_t q = 0; q < pl; q++) { uint8_t pb = m7_b(m); if (q < 8) cc[k].props[q] = pb; } cc[k].plen = (uint8_t)(pl > 8 ? 8 : pl); }
                tin += ni; tout += no;
            }
            uint32_t bi = 0, bo = 0; uint64_t nb = tout - 1;
            for (uint64_t q = 0; q < nb; q++) { bi = (uint32_t)m7_num(m); bo = (uint32_t)m7_num(m); }
            int first = 0;
            if (nc == 2) { if (nb != 1 || bi > 1 || bo > 1 || bi == bo) { ar_fehler(a, "7z-Kopf ungueltig."); return -1; } first = (int)bo; }
            (void)tin; f->nc = (uint8_t)nc;
            f->c[0] = cc[first]; if (nc == 2) f->c[1] = cc[1 - first];
            /* Reihenfolge der Ausgabegroessen: nach urspruenglichem Index; hier merken, spaeter zuordnen */
            f->crc_ok = (uint8_t)first;               /* vorlaeufig: Index des ersten Kodierers */
            f->pack_pos = pp; pp += ar7_ps[fi < (int)ar7_npack ? fi : 0]; f->pack_size = ar7_ps[fi < (int)ar7_npack ? fi : 0];
        }
        if (m7_num(m) != 0xC) { ar_fehler(a, "7z-Kopf ungueltig."); return -1; }
        for (int fi = 0; fi < ar7_nf; fi++) {
            struct ar7_folder* f = &ar7_f[fi]; int first = f->crc_ok; uint64_t u0 = m7_num(m), u1 = 0; if (f->nc == 2) u1 = m7_num(m);
            if (f->nc == 1) f->c[0].usz = u0; else { f->c[0].usz = first == 0 ? u0 : u1; f->c[1].usz = first == 0 ? u1 : u0; }
            f->usz = f->c[f->nc - 1].usz; f->crc_ok = 0;
        }
        for (;;) { id = m7_num(m); if (id == 0 || m->err) break; if (id == 0xA) { m7_digests(m, (uint32_t)ar7_nf, ar7m->fc, ar7m->fk); for (int i = 0; i < ar7_nf; i++) { ar7_f[i].crc = ar7m->fc[i]; ar7_f[i].crc_ok = ar7m->fk[i]; } } else m7_skip(m, m7_num(m)); }
        id = m7_num(m);
    }
    for (int i = 0; i < ar7_nf; i++) ar7_nsub[i] = 1;
    if (id == 8) {
        id = m7_num(m);
        if (id == 0xD) { for (int i = 0; i < ar7_nf; i++) { uint64_t q = m7_num(m); if (q > AR7_MAXF) { ar_fehler(a, "7z: zu viele Dateien in einem Ordner."); return -1; } ar7_nsub[i] = (uint32_t)q; } id = m7_num(m); }
        uint64_t tot = 0; for (int i = 0; i < ar7_nf; i++) tot += ar7_nsub[i];
        if (tot > AR7_MAXF) { ar_fehler(a, "7z: zu viele Dateien."); return -1; } ar7_nss = (uint32_t)tot;
        uint32_t k = 0;
        for (int i = 0; i < ar7_nf; i++) {
            uint64_t sum = 0;
            if (ar7_nsub[i] == 0) continue;
            for (uint32_t q = 0; q + 1 < ar7_nsub[i]; q++) { uint64_t s = (id == 9) ? m7_num(m) : 0; ar7_ss[k++] = s; sum += s; }
            ar7_ss[k++] = ar7_f[i].usz >= sum ? ar7_f[i].usz - sum : 0;
        }
        if (id == 9) id = m7_num(m);
        for (uint32_t i = 0; i < ar7_nss; i++) ar7_scok[i] = 0;
        { uint32_t kk = 0; for (int i = 0; i < ar7_nf; i++) { if (ar7_nsub[i] == 1 && ar7_f[i].crc_ok) { ar7_sc[kk] = ar7_f[i].crc; ar7_scok[kk] = 1; } kk += ar7_nsub[i]; } }
        for (;;) {
            if (id == 0 || m->err) break;
            if (id == 0xA) {
                uint32_t need = 0; for (int i = 0; i < ar7_nf; i++) if (!(ar7_nsub[i] == 1 && ar7_f[i].crc_ok)) need += ar7_nsub[i];
                uint32_t* dc = ar7m->dc; uint8_t* dk = ar7m->dk; m7_digests(m, need, dc, dk);
                uint32_t di = 0, kk = 0;
                for (int i = 0; i < ar7_nf; i++) { if (ar7_nsub[i] == 1 && ar7_f[i].crc_ok) { kk++; continue; } for (uint32_t q = 0; q < ar7_nsub[i]; q++) { ar7_sc[kk] = dc[di]; ar7_scok[kk] = dk[di]; kk++; di++; } }
            } else m7_skip(m, m7_num(m));
            id = m7_num(m);
        }
        id = m7_num(m);
    } else {
        uint32_t k = 0; for (int i = 0; i < ar7_nf; i++) { ar7_ss[k] = ar7_f[i].usz; ar7_sc[k] = ar7_f[i].crc; ar7_scok[k] = ar7_f[i].crc_ok; k++; } ar7_nss = (uint32_t)ar7_nf;
    }
    (void)id; return m->err ? -1 : 0;
}
static inline int ar_7z_oeffnen(struct ar* a) {
    uint8_t h[32];
    if (a->gesamt < 32 || a->lies(a->u, 0, h, 32) != 32 || h[0] != '7' || h[1] != 'z' || h[2] != 0xBC || h[3] != 0xAF || h[4] != 0x27 || h[5] != 0x1C) return 0;
    if (ar_crc(0, h + 12, 20) != ar_u32(h + 8)) { ar_fehler(a, "7z-Kopf beschaedigt (Pruefsumme)."); return -1; }
    uint64_t off = ar_u64(h + 12), sz = ar_u64(h + 20); uint32_t hc = ar_u32(h + 28);
    if (!ar7m) { ar_fehler(a, "7z: kein Speicher fuer die Tabellen."); return -1; }
    a->art = AR_7Z; ar_scopy(a->info, "7z-Archiv", sizeof a->info);
    if (sz == 0) return 1;
    if (32 + off + sz > a->gesamt || off > a->gesamt) { ar_fehler(a, "7z-Archiv abgeschnitten (Verzeichnis fehlt)."); a->art = 0; return -1; }
    if (sz > AR7_HDR_OUT || (sz > AR7_HDR_IN)) { ar_fehler(a, "7z-Verzeichnis zu gross."); a->art = 0; return -1; }
    if (a->lies(a->u, 32 + off, ar7_hin, (uint32_t)sz) != (int)sz) { ar_fehler(a, "7z-Verzeichnis nicht lesbar."); a->art = 0; return -1; }
    if (ar_crc(0, ar7_hin, (uint32_t)sz) != hc) { ar_fehler(a, "7z-Verzeichnis beschaedigt (Pruefsumme)."); a->art = 0; return -1; }
    struct ar7_m m; m.p = ar7_hin; m.n = (uint32_t)sz; m.i = 0; m.err = 0;
    for (int runde = 0; runde < 3; runde++) {
        uint64_t id = m7_num(&m);
        if (id == 0x17) {
            if (m7_streams(a, &m)) { a->art = 0; if (!a->fehler[0]) ar_fehler(a, "7z-Verzeichnis ungueltig."); return -1; }
            if (ar7_nf < 1) { ar_fehler(a, "7z-Verzeichnis ungueltig."); a->art = 0; return -1; }
            uint64_t un = ar7_f[0].usz; if (un > AR7_HDR_OUT) { ar_fehler(a, "7z-Verzeichnis zu gross."); a->art = 0; return -1; }
            struct { uint32_t n; } cap; cap.n = 0;
            static struct { uint8_t* d; uint32_t n; } hs;
            hs.d = ar7_hout; hs.n = 0;
            struct ar7_in dummy; (void)dummy;
            int r = ar7_run(a, 0, ar7_hdr_cb, &hs);
            if (r != 0 || hs.n != (uint32_t)un) { a->art = 0; if (!a->fehler[0]) ar_fehler(a, "7z-Verzeichnis nicht entpackbar."); return -1; }
            if (ar7_f[0].crc_ok && ar_crc(0, ar7_hout, hs.n) != ar7_f[0].crc) { ar_fehler(a, "7z-Verzeichnis beschaedigt (Pruefsumme)."); a->art = 0; return -1; }
            m.p = ar7_hout; m.n = hs.n; m.i = 0; m.err = 0; (void)cap;
            continue;
        }
        if (id != 1) { ar_fehler(a, "7z-Verzeichnis ungueltig."); a->art = 0; return -1; }
        break;
    }
    ar7_nf = 0; ar7_nss = 0;
    uint32_t nfiles = 0; uint8_t* emptyS = ar7m->emptyS; uint8_t* emptyF = ar7m->emptyF; static uint8_t* names; static uint32_t nameoff, namelen; static uint8_t anti[8]; (void)anti;
    uint32_t nemp = 0; int have_names = 0; names = 0; nameoff = namelen = 0;
    for (;;) {
        uint64_t id = m7_num(&m);
        if (id == 0 || m.err) break;
        if (id == 2) { for (;;) { uint64_t t = m7_num(&m); if (t == 0 || m.err) break; m7_skip(&m, m7_num(&m)); } continue; }
        if (id == 3) { ar_fehler(a, "7z: zusaetzliche Datenstroeme werden nicht unterstuetzt."); a->art = 0; return -1; }
        if (id == 4) { if (m7_streams(a, &m)) { a->art = 0; if (!a->fehler[0]) ar_fehler(a, "7z-Verzeichnis ungueltig."); return -1; } continue; }
        if (id == 5) {
            uint64_t nfl = m7_num(&m); if (nfl > AR7_MAXF || nfl > a->cap + 0u) { if (nfl > AR7_MAXF) { a->abgeschnitten = 1; } } nfiles = (uint32_t)(nfl > AR7_MAXF ? AR7_MAXF : nfl);
            if (nfl > AR7_MAXF) { ar_fehler(a, "7z: mehr als 20000 Eintraege - zu gross fuer diese Ansicht."); a->art = 0; return -1; }
            for (uint32_t i = 0; i < nfiles; i++) emptyS[i] = emptyF[i] = 0;
            for (;;) {
                uint64_t t = m7_num(&m); if (t == 0 || m.err) break; uint64_t sz2 = m7_num(&m); uint32_t end = m.i + (uint32_t)(sz2 > m.n - m.i ? m.n - m.i : sz2);
                if (t == 0x0E) { m7_bits(&m, emptyS, nfiles); nemp = 0; for (uint32_t i = 0; i < nfiles; i++) nemp += emptyS[i]; }
                else if (t == 0x0F) { uint8_t* tmp = ar7m->tmp; m7_bits(&m, tmp, nemp); uint32_t q = 0; for (uint32_t i = 0; i < nfiles; i++) if (emptyS[i]) emptyF[i] = tmp[q++]; }
                else if (t == 0x11) { if (m7_b(&m) == 0) { names = (uint8_t*)m.p + m.i; nameoff = 0; namelen = end - m.i; have_names = 1; } }
                m.i = end;
            }
            continue;
        }
        m7_skip(&m, m7_num(&m));
    }
    if (m.err) { ar_fehler(a, "7z-Verzeichnis beschaedigt."); a->art = 0; return -1; }
    uint32_t stream = 0, nlen = 0; (void)nlen;
    int folder = 0; uint32_t in_folder = 0; uint64_t foff = 0;
    for (uint32_t i = 0; i < nfiles; i++) {
        char nm[AR_NAME]; nm[0] = 0;
        if (have_names) {
            int o = 0; uint32_t q = nameoff;
            while (q + 1 < namelen) { uint32_t cp = names[q] | ((uint32_t)names[q + 1] << 8); q += 2; if (cp == 0) break; if (cp >= 0xD800 && cp < 0xE000) { if (cp < 0xDC00 && q + 1 < namelen) q += 2; cp = '_'; } char ch = cp == '\\' ? '/' : (cp < 256 && cp >= 32 ? (char)cp : '_'); if (o < AR_NAME - 1) nm[o++] = ch; }
            nm[o] = 0; nameoff = q;
        }
        if (!nm[0]) { ar_scopy(nm, "Datei_", sizeof nm); ar_zahl(nm, i + 1, sizeof nm); }
        int ord = 0; uint64_t gr = 0; uint32_t crc = 0; int crc_ok = 0; int fo = 0; uint64_t eoff = 0;
        if (emptyS[i]) ord = !emptyF[i];
        else {
            while (folder < ar7_nf && in_folder >= ar7_nsub[folder]) { folder++; in_folder = 0; foff = 0; }
            if (folder >= ar7_nf || stream >= ar7_nss) { ar_fehler(a, "7z-Verzeichnis passt nicht zu den Daten."); break; }
            gr = ar7_ss[stream]; crc = ar7_sc[stream]; crc_ok = ar7_scok[stream]; fo = folder; eoff = foff; foff += gr; in_folder++; stream++;
        }
        int nn = ar_len(nm); while (nn > 0 && nm[nn - 1] == '/') nm[--nn] = 0; int a0 = 0; while (nm[a0] == '/') a0++;
        if (nn - a0 <= 0) continue;
        int idx = ar_neu(a, nm + a0); if (idx < 0) break;
        struct ar_eintrag* e = &a->e[idx]; e->ordner = (uint8_t)ord; e->groesse = gr; e->gepackt = 0; e->off = eoff; e->crc = crc; e->meth = (uint16_t)fo; e->flags = crc_ok ? 0x100 : 0;
    }
    ar_scopy(a->info, "7z-Archiv", sizeof a->info);
    return 1;
}

/* ───────────── Oeffnen ───────────── */
/* 1 = ok (a->art gesetzt), 0 = Format nicht erkannt, -1 = Fehler (a->fehler). e/cap: Platz fuer Eintraege. hint: Dateiname (fuer .gz ohne Namen) */
static inline int ar_oeffnen(struct ar* a, ar_lies_fn lies, void* u, uint64_t gesamt, struct ar_eintrag* e, int cap, const char* hint) {
    uint8_t* z = (uint8_t*)a; for (uint32_t i = 0; i < sizeof *a; i++) z[i] = 0;
    a->lies = lies; a->u = u; a->gesamt = gesamt; a->e = e; a->cap = cap;
    if (gesamt < 18) { ar_fehler(a, "Die Datei ist zu klein fuer ein Archiv."); return -1; }
    uint8_t h[512]; for (int i = 0; i < 512; i++) h[i] = 0;
    if (lies(u, 0, h, gesamt < 512 ? (uint32_t)gesamt : 512) != (int)(gesamt < 512 ? gesamt : 512)) { ar_fehler(a, "Die Datei konnte nicht gelesen werden."); return -1; }
    int r;
    if (h[0] == 'P' && h[1] == 'K') { r = ar_zip_oeffnen(a); if (r) return r; ar_fehler(a, "ZIP-Verzeichnis nicht gefunden (Datei abgeschnitten oder beschaedigt?)."); return -1; }
    if (h[0] == '7' && h[1] == 'z' && h[2] == 0xBC && h[3] == 0xAF) { r = ar_7z_oeffnen(a); if (r) return r; }
    if (h[0] == 0x1F && h[1] == 0x8B) { r = ar_gz_oeffnen(a, hint); if (r) return r; ar_fehler(a, "GZIP-Kopf ungueltig."); return -1; }
    if (gesamt >= 512 && ar_tar_gueltig(h)) { r = ar_tar_oeffnen(a, 0); if (r) return r; }
    if (gesamt >= 512) { r = ar_iso_oeffnen(a); if (r) return r; r = ar_fat_oeffnen(a); if (r) return r; }
    r = ar_zip_oeffnen(a); if (r) return r;       /* ZIP mit vorangestellten Daten */
    ar_fehler(a, "Das Format wurde nicht erkannt (unterstuetzt: ZIP, 7z, GZ, TGZ, TAR, ISO, FAT-Abbild).");
    return 0;
}

/* ───────────── Lesen / Entpacken ───────────── */
/* Ein Eintrag (oder ein Ausschnitt davon) wird in Stuecken an aus() gegeben. Rueckgabe: 0 ok, -1 Fehler (a->fehler), -2 vom Aufrufer abgebrochen.
 * von/max: Ausschnitt (max = ~0ull fuer alles). CRC wird nur geprueft, wenn der ganze Eintrag gelesen wurde und das Format eine Summe hat. */
struct ar_sk { ar_schreib_fn aus; void* au; uint64_t skip, rest; int fertig, abbr, ganz; uint32_t crc; };
static int ar_sk_cb(void* u, const uint8_t* d, uint32_t n) {
    struct ar_sk* s = (struct ar_sk*)u;
    if (s->fertig) return 1;
    if (s->skip) { if (s->skip >= n) { s->skip -= n; return 0; } d += s->skip; n -= (uint32_t)s->skip; s->skip = 0; }
    if ((uint64_t)n > s->rest) n = (uint32_t)s->rest;
    if (n) s->crc = ar_crc(s->crc, d, n);
    if (n && s->aus(s->au, d, n)) { s->abbr = 1; s->fertig = 1; return 1; }
    s->rest -= n; if (!s->rest && !s->ganz) { s->fertig = 1; return 1; }
    return 0;
}
static inline int ar_inf_lauf(struct ar* a, uint64_t pos, uint64_t ende, struct ar_sk* sk, uint64_t* soll_n, uint32_t* soll_crc, int* ganz) {
    struct ar_inf* s = &ar_inf_g;
    ar_inf_start(s, a->lies, a->u, pos, ende, ar_sk_cb, sk);
    int r = ar_inflate(s);
    if (sk->abbr) return -2;
    if (sk->fertig) return 0;                       /* Ausschnitt vollstaendig */
    if (r < 0 || s->err) { ar_fehler(a, "Gepackte Daten beschaedigt."); return -1; }
    if (ganz && *ganz) { if (soll_n && s->aus_n != *soll_n) { ar_fehler(a, "Groesse stimmt nicht (Daten beschaedigt)."); return -1; } if (soll_crc && s->crc != *soll_crc) { ar_fehler(a, "Pruefsumme stimmt nicht (Daten beschaedigt)."); return -1; } }
    return 0;
}
static inline int ar_lesen(struct ar* a, int idx, ar_schreib_fn aus, void* au, uint64_t von, uint64_t max) {
    if (idx < 0 || idx >= a->n) return -1;
    struct ar_eintrag* e = &a->e[idx];
    if (e->ordner) return 0;
    uint64_t gr = e->groesse; if (von >= gr) return 0;
    uint64_t soll = gr - von; if (max < soll) soll = max;
    int ganz = (von == 0 && soll == gr);
    struct ar_sk sk; sk.aus = aus; sk.au = au; sk.skip = 0; sk.rest = soll; sk.fertig = 0; sk.abbr = 0; sk.ganz = ganz; sk.crc = 0;
    uint8_t buf[4096];
    if (a->art == AR_ZIP) {
        if (e->flags & 1) { ar_fehler(a, "Verschluesselte Eintraege werden nicht unterstuetzt."); return -1; }
        if (e->meth != 0 && e->meth != 8) { ar_fehler(a, "Packverfahren wird nicht unterstuetzt (nur gespeichert und Deflate)."); return -1; }
        uint8_t h[30]; if (a->lies(a->u, e->off, h, 30) != 30 || ar_u32(h) != 0x04034b50u) { ar_fehler(a, "ZIP-Eintragskopf beschaedigt."); return -1; }
        uint64_t ds = e->off + 30 + ar_u16(h + 26) + ar_u16(h + 28);
        if (ds + e->gepackt > a->gesamt) { ar_fehler(a, "ZIP-Eintrag reicht ueber das Dateiende (abgeschnitten?)."); return -1; }
        if (e->meth == 0) {
            uint32_t crc = 0; uint64_t p = von, rest = soll;
            while (rest) { uint32_t k = rest > sizeof buf ? (uint32_t)sizeof buf : (uint32_t)rest; if (a->lies(a->u, ds + p, buf, k) != (int)k) { ar_fehler(a, "Lesefehler."); return -1; } crc = ar_crc(crc, buf, k); if (aus(au, buf, k)) return -2; p += k; rest -= k; }
            if (ganz && crc != e->crc) { ar_fehler(a, "Pruefsumme stimmt nicht (Daten beschaedigt)."); return -1; }
            return 0;
        }
        sk.skip = von; uint32_t sc = e->crc;
        return ar_inf_lauf(a, ds, ds + e->gepackt, &sk, &gr, &sc, &ganz);
    }
    if (a->art == AR_TAR || a->art == AR_ISO) {
        uint64_t p = e->off + von, rest = soll;
        while (rest) { uint32_t k = rest > sizeof buf ? (uint32_t)sizeof buf : (uint32_t)rest; if (a->lies(a->u, p, buf, k) != (int)k) { ar_fehler(a, "Datei endet vorzeitig (abgeschnitten?)."); return -1; } if (aus(au, buf, k)) return -2; p += k; rest -= k; }
        return 0;
    }
    if (a->art == AR_GZ) {
        sk.skip = von; uint32_t sc = a->gz_crc; uint64_t sg = gr; (void)sg;
        return ar_inf_lauf(a, a->gz_start, a->gz_ende, &sk, 0, &sc, &ganz);
    }
    if (a->art == AR_7Z) {
        sk.skip = e->off + von; sk.ganz = 0;
        int r7 = ar7_run(a, e->meth, ar_sk_cb, &sk);
        if (sk.abbr) return -2;
        if (r7 == -2 && sk.fertig) { if (ganz && (e->flags & 0x100) && sk.crc != e->crc) { ar_fehler(a, "Pruefsumme stimmt nicht (Daten beschaedigt)."); return -1; } return 0; }
        if (r7 == 0 && sk.fertig) return 0;
        if (r7 == 0) { ar_fehler(a, "7z-Daten kuerzer als angegeben."); return -1; }
        return -1;
    }
    if (a->art == AR_TGZ) {
        sk.skip = e->off + von;
        return ar_inf_lauf(a, a->gz_start, a->gz_ende, &sk, 0, 0, 0);
    }
    if (a->art == AR_FAT) {
        uint32_t cs = a->spc * a->bps; uint32_t c = (uint32_t)e->off; uint64_t pos = 0, rest = soll; uint32_t guard = 0;
        while (rest) {
            if (ar_fat_ende(a, c) || ++guard > a->nclus + 2) { ar_fehler(a, "FAT-Kette endet vorzeitig (Abbild beschaedigt)."); return -1; }
            if (pos + cs > von) {
                uint64_t o = von > pos ? von - pos : 0; uint64_t cl = cs - o; if (cl > rest) cl = rest;
                while (cl) { uint32_t k = cl > sizeof buf ? (uint32_t)sizeof buf : (uint32_t)cl; if (a->lies(a->u, ar_fat_cl_off(a, c) + o, buf, k) != (int)k) { ar_fehler(a, "Abbild endet vorzeitig."); return -1; } if (aus(au, buf, k)) return -2; o += k; cl -= k; rest -= k; }
            }
            pos += cs; c = ar_fat_next(a, c);
        }
        return 0;
    }
    return -1;
}

/* Mehrere Eintraege (sel[i] != 0) nacheinander. TGZ: ein Durchlauf. beginn() liefert 0 = ok, 1 = ueberspringen, <0 Abbruch.
 * ende(ok) wird nach jedem begonnenen Eintrag gerufen. Rueckgabe: Anzahl fehlerhafter Eintraege, oder -2 bei Abbruch. */
struct ar_ev { int (*beginn)(void* u, int idx); int (*daten)(void* u, const uint8_t* d, uint32_t n); void (*ende)(void* u, int idx, int ok); void* u; };
struct ar_tg { struct ar* a; const uint8_t* sel; struct ar_ev* ev; uint64_t pos; int i; int offen; int abbr; int nf; uint64_t rest; int nend, lastsel, stop; uint32_t crc; };
static void ar_tg_weiter(struct ar_tg* g) {
    for (;;) {
        if (g->offen && g->rest == 0) {
            struct ar_eintrag* e0 = &g->a->e[g->i]; int ok = 1;
            if (g->a->art == AR_7Z && (e0->flags & 0x100) && g->crc != e0->crc) { ok = 0; g->a->nfehler++; ar_fehler(g->a, "Pruefsumme stimmt nicht (Daten beschaedigt)."); }
            g->ev->ende(g->ev->u, g->i, ok); g->offen = 0; g->i++;
        }
        if (g->offen || g->i >= g->nend) return;
        struct ar_eintrag* e = &g->a->e[g->i];
        if (!g->sel[g->i] || e->ordner || e->groesse == 0) {
            if (g->sel[g->i]) { int r = g->ev->beginn(g->ev->u, g->i); if (r < 0) { g->abbr = 1; return; } if (r == 0 && !e->ordner) g->ev->ende(g->ev->u, g->i, 1); }
            g->i++; continue;
        }
        if (e->off > g->pos) return;                    /* Daten noch nicht erreicht */
        int r = g->ev->beginn(g->ev->u, g->i); if (r < 0) { g->abbr = 1; return; }
        if (r > 0) { g->i++; continue; }
        g->offen = 1; g->rest = e->groesse; g->crc = 0; return;
    }
}
static int ar_tg_cb(void* u, const uint8_t* d, uint32_t n) {
    struct ar_tg* g = (struct ar_tg*)u;
    while (n) {
        ar_tg_weiter(g);
        if (g->abbr) return 1;
        if (!g->offen && g->i > g->lastsel) { g->stop = 1; return 1; }       /* nichts Gewaehltes mehr voraus */
        if (g->i >= g->nend) return 0;                    /* Rest (Auffuellung) lesen, damit die Summe am Ende pruefbar ist */
        if (!g->offen) {                                  /* bis zum naechsten Eintrag ueberspringen */
            uint64_t bis = g->a->e[g->i].off; uint64_t k = bis > g->pos ? bis - g->pos : n; if (k > n) k = n;
            if (k == 0) k = n;
            g->pos += k; d += k; n -= (uint32_t)k; continue;
        }
        uint64_t k = n < g->rest ? n : g->rest;
        g->crc = ar_crc(g->crc, d, (uint32_t)k);
        if (g->ev->daten(g->ev->u, d, (uint32_t)k)) { g->abbr = 1; g->ev->ende(g->ev->u, g->i, 0); g->offen = 0; return 1; }
        g->pos += k; g->rest -= k; d += k; n -= (uint32_t)k;
        if (g->rest == 0) ar_tg_weiter(g);
        if (g->abbr) return 1;
    }
    if (!g->offen && g->i > g->lastsel) { g->stop = 1; return 1; }
    return 0;
}
static inline int ar_alle(struct ar* a, const uint8_t* sel, struct ar_ev* ev) {
    a->nfehler = 0;
    if (a->art == AR_TGZ) {
        struct ar_tg g; g.a = a; g.sel = sel; g.ev = ev; g.pos = 0; g.i = 0; g.offen = 0; g.abbr = 0; g.nf = 0; g.rest = 0; g.nend = a->n; g.lastsel = a->n; g.stop = 0; g.crc = 0;
        ar_tg_weiter(&g); int vr = -9;
        if (!g.abbr && g.i < a->n) {
            ar_inf_start(&ar_inf_g, a->lies, a->u, a->gz_start, a->gz_ende, ar_tg_cb, &g);
            int r = ar_inflate(&ar_inf_g); vr = r;
            if (!g.abbr && (r < 0 || ar_inf_g.err) && g.i < a->n) { ar_fehler(a, "GZIP-Daten beschaedigt."); if (g.offen) { ev->ende(ev->u, g.i, 0); a->nfehler++; g.offen = 0; g.i++; } for (int q = g.i; q < a->n; q++) if (sel[q] && !a->e[q].ordner) a->nfehler++; }
        }
        if (!g.abbr && vr == 0 && ar_inf_g.crc != a->gz_crc) { ar_fehler(a, "GZIP-Pruefsumme stimmt nicht (Daten beschaedigt)."); a->nfehler++; }
        ar_tg_weiter(&g);
        return g.abbr ? -2 : a->nfehler;
    }
    if (a->art == AR_7Z) {
        uint8_t* sel2 = ar7m->sel2; int* fmin = ar7m->fmin; int* fmax = ar7m->fmax; int* flast = ar7m->flast;
        if (a->n > AR7_MAXF) return -1;
        for (int i = 0; i < ar7_nf; i++) fmin[i] = fmax[i] = flast[i] = -1;
        for (int i = 0; i < a->n; i++) {
            struct ar_eintrag* e = &a->e[i]; sel2[i] = 0;
            if (e->ordner || e->groesse == 0) { if (sel[i]) { int r = ev->beginn(ev->u, i); if (r < 0) return -2; if (r == 0 && !e->ordner) ev->ende(ev->u, i, 1); } continue; }
            int f = e->meth; if (f >= ar7_nf) continue;
            if (fmin[f] < 0) fmin[f] = i; fmax[f] = i; if (sel[i]) { sel2[i] = 1; flast[f] = i; }
        }
        for (int f = 0; f < ar7_nf; f++) {
            if (flast[f] < 0) continue;
            struct ar_tg g; g.a = a; g.sel = sel2; g.ev = ev; g.pos = 0; g.i = fmin[f]; g.offen = 0; g.abbr = 0; g.nf = 0; g.rest = 0; g.nend = fmax[f] + 1; g.lastsel = flast[f]; g.stop = 0; g.crc = 0;
            ar_tg_weiter(&g);
            int r = g.abbr ? -2 : ar7_run(a, f, ar_tg_cb, &g);
            if (g.abbr) return -2;
            if (r == -1 && !g.stop) { if (g.offen) { ev->ende(ev->u, g.i, 0); a->nfehler++; g.offen = 0; g.i++; } for (int q = g.i; q <= flast[f]; q++) if (sel2[q]) a->nfehler++; }
            else if (r == 0 && g.offen) { ev->ende(ev->u, g.i, 0); a->nfehler++; }
            else if (r == 0 || g.stop) { ar_tg_weiter(&g); }
        }
        return a->nfehler;
    }
    for (int i = 0; i < a->n; i++) {
        if (!sel[i]) continue;
        int r = ev->beginn(ev->u, i);
        if (r < 0) return -2;
        if (r > 0) continue;
        int z = a->e[i].ordner ? 0 : ar_lesen(a, i, ev->daten, ev->u, 0, ~0ull);
        ev->ende(ev->u, i, z == 0);
        if (z == -2) return -2;
        if (z < 0) a->nfehler++;
    }
    return a->nfehler;
}
#endif
