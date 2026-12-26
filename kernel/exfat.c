/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* exFAT - siehe exfat.h. */
#include "exfat.h"
#include "trim.h"
#include "exfat_upcase.h"

#ifdef EXFAT_HOST
/* Test am Rechner (tools/exfat_test.c): Abbilddatei statt Platte */
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
extern int ex_host_lesen(int drive, uint64_t lba, uint32_t n, void* buf);
extern int ex_host_schreiben(int drive, uint64_t lba, uint32_t n, const void* buf);
#define ex_lesen ex_host_lesen
#define ex_schreiben ex_host_schreiben
#define ex_alloc(n) calloc(1, n)
#define ex_frei(p) free(p)
static void ex_jetzt(uint16_t* d, uint16_t* z) { *d = (uint16_t)((46 << 9) | (11 << 5) | 20); *z = (uint16_t)((12 << 11) | (0 << 5)); }
static uint32_t ex_zufall(void) { return 0x12345678u; }
#elif defined(EXFAT_EXTERN)
/* Bootmanager/Loader (UEFI): Ein-/Ausgabe und Speicher kommen von dort (boot/exfat_efi.h) */
extern int   ex_ext_lesen(int drive, uint64_t lba, uint32_t n, void* buf);
extern int   ex_ext_schreiben(int drive, uint64_t lba, uint32_t n, const void* buf);
extern void* ex_ext_alloc(uint64_t n);   /* genullt */
extern void  ex_ext_frei(void* p);
#define ex_lesen ex_ext_lesen
#define ex_schreiben ex_ext_schreiben
#define ex_alloc(n) ex_ext_alloc(n)
#define ex_frei(p) ex_ext_frei(p)
static void ex_jetzt(uint16_t* d, uint16_t* z) { *d = (uint16_t)((46 << 9) | (1 << 5) | 1); *z = 0; }
static uint32_t ex_zufall(void) { return 0x57E95F00u; }
#else
#include "ata.h"
#include "heap.h"
#include "string.h"
#include "rtc.h"
#include "timer.h"
static int ex_lesen(int drive, uint64_t lba, uint32_t n, void* buf) { return ata_read_sectors(drive, lba, n, buf); }
static int ex_schreiben(int drive, uint64_t lba, uint32_t n, const void* buf) { return ata_write_sectors(drive, lba, n, buf); }
static void* ex_alloc(uint64_t n) { void* p = kmalloc((size_t)n); if (p) memset(p, 0, (size_t)n); return p; }
#define ex_frei(p) kfree(p)
static void ex_jetzt(uint16_t* d, uint16_t* z) {
    struct rtc_time t; rtc_read(&t);
    int j = (int)t.year - 1980; if (j < 0) j = 0; if (j > 127) j = 127;
    *d = (uint16_t)((j << 9) | ((t.month & 0x0F) << 5) | (t.day & 0x1F));
    *z = (uint16_t)(((t.hours & 0x1F) << 11) | ((t.minutes & 0x3F) << 5) | ((t.seconds / 2) & 0x1F));
}
static uint32_t ex_zufall(void) { uint16_t d, z; ex_jetzt(&d, &z); return ((uint32_t)d << 16 | z) ^ (uint32_t)timer_get_ticks() * 2654435761u; }
#endif

/* Jeder Schreibzugriff auf einen exFAT-Datentraeger zaehlt mit: ScanDisk und Defrag geben in Pausen die Kernel-Sperre
 * frei und erkennen so, ob in der Zwischenzeit jemand anderes geschrieben hat (wie fat32_schreibzaehler). */
static volatile uint32_t g_ex_schreibzaehler;
uint32_t exfat_schreibzaehler(void) { return g_ex_schreibzaehler; }
static int ex_schreiben_z(int drive, uint64_t lba, uint32_t n, const void* buf) { g_ex_schreibzaehler++; return ex_schreiben(drive, lba, n, buf); }

#define SEK 512u
#define EOC 0xFFFFFFFFu
#define MAX_BM_CL 8192   /* Cluster der Belegungstabelle (Bitmap), die beim Einhaengen gemerkt werden */
#ifndef EX_LUECKE
#define EX_LUECKE 0x40000000u   /* Luecken in Stuecken von 1 GB nullen */
#endif

struct exfat_vol {
    int drive; uint64_t lba, laenge;
    uint32_t fat_off, fat_len, heap_off, cl_anzahl, wurzel_cl;
    uint32_t spc, cl_bytes, cl_shift;
    uint32_t bm_cl[MAX_BM_CL]; uint32_t bm_cl_n; uint64_t bm_laenge;
    uint32_t frei, hinweis;
    /* Zwischenspeicher: je ein Sektor FAT, Bitmap, Ordner */
    uint8_t fat_puf[SEK]; uint32_t fat_sek; int fat_dirty;
    uint8_t bm_puf[SEK]; uint64_t bm_sek; int bm_dirty;
    uint8_t dir_puf[SEK]; uint64_t dir_sek;
    /* Kettenposition (sequentielles Lesen langer FAT-Ketten) */
    uint32_t k_erster, k_index, k_cl;
    int geschrieben;            /* erster Schreibzugriff: PercentInUse auf "unbekannt" */
    uint16_t up[256];           /* Grossschreibung der Zeichen 0..255 laut Tabelle DIESES Datentraegers */
    int aktive_fat;             /* TexFAT (zwei FATs): welche FAT/Bitmap gilt (VolumeFlags.ActiveFat) */
    int nur_lesen;              /* 1 = keine Schreibzugriffe (Startschutz wie fat32_enable_write(0)), siehe exfat_nur_lesen_setzen() */
    uint8_t null64[SEK * 64];
    /* Zwischenpuffer fuer ganze Sektoren: der Puffer des Aufrufers kann im Adressraum eines Programms liegen (Windows-
     * ReadFile/WriteFile, Linux read/write) und ist dann physisch nicht zusammenhaengend - die Treiber (NVMe-PRP, DMA)
     * setzen das aber voraus. Wie FAT32 (Cluster-Puffer im Kern) geht deshalb alles ueber diesen Puffer. */
    uint8_t zwischen[SEK * 64];
};

static uint16_t le16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t le32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint64_t le64(const uint8_t* p) { return le32(p) | ((uint64_t)le32(p + 4) << 32); }
static void s16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void s32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static void s64(uint8_t* p, uint64_t v) { s32(p, (uint32_t)v); s32(p + 4, (uint32_t)(v >> 32)); }
static void mset(void* d, int c, uint32_t n) { uint8_t* q = d; while (n--) *q++ = (uint8_t)c; }
static void mcpy(void* d, const void* s, uint32_t n) {   /* 8 Byte je Schritt, wenn beide ausgerichtet (Zwischenpuffer) */
    uint8_t* q = d; const uint8_t* r = s;
    if ((((uintptr_t)q | (uintptr_t)r) & 7) == 0) { while (n >= 8) { *(uint64_t*)q = *(const uint64_t*)r; q += 8; r += 8; n -= 8; } }
    while (n--) *q++ = *r++;
}

/* Grossschreibung nach der Tabelle des Datentraegers (beim Einhaengen gelesen). Zeichen ab 256 kommen in Namen
 * dieses Systems nicht vor (siehe name_aus_satz) und bleiben unveraendert. */
static uint16_t gross(const struct exfat_vol* v, uint16_t c) { return c < 256 ? v->up[c] : c; }
/* Tabelle (komprimiert: 0xFFFF n = n Zeichen ohne Aenderung) bis Zeichen 255 auspacken */
static void up_auspacken(uint16_t* up, const uint16_t* t, uint32_t n) {
    uint32_t c = 0;
    for (uint32_t i = 0; i < n && c < 256; i++) {
        if (t[i] == 0xFFFF && i + 1 < n) { uint32_t k = t[++i]; while (k-- && c < 256) { up[c] = (uint16_t)c; c++; } }
        else up[c++] = t[i];
    }
    while (c < 256) { up[c] = (uint16_t)c; c++; }
}

/* ───── Sektoren ───── */
static int sek_l(struct exfat_vol* v, uint64_t rel, void* b) { return ex_lesen(v->drive, v->lba + rel, 1, b); }
static int sek_s(struct exfat_vol* v, uint64_t rel, const void* b) { return ex_schreiben_z(v->drive, v->lba + rel, 1, b); }
static uint64_t cl_sek(struct exfat_vol* v, uint32_t cl) { return (uint64_t)v->heap_off + ((uint64_t)(cl - 2) << v->cl_shift); }

/* ───── FAT ───── */
static int fat_puf_holen(struct exfat_vol* v, uint32_t sek) {
    if (v->fat_sek == sek) return 0;
    if (v->fat_dirty) { if (sek_s(v, v->fat_off + v->fat_sek, v->fat_puf)) return -1; v->fat_dirty = 0; }
    if (sek_l(v, v->fat_off + sek, v->fat_puf)) { v->fat_sek = 0xFFFFFFFFu; return -1; }
    v->fat_sek = sek; return 0;
}
static uint32_t fat_l(struct exfat_vol* v, uint32_t cl) {
    if (cl < 2 || cl >= v->cl_anzahl + 2) return EOC;
    if (fat_puf_holen(v, cl / 128)) return EOC;
    return le32(v->fat_puf + (cl % 128) * 4);
}
static int fat_s(struct exfat_vol* v, uint32_t cl, uint32_t wert) {
    if (cl < 2 || cl >= v->cl_anzahl + 2) return -1;
    if (fat_puf_holen(v, cl / 128)) return -1;
    s32(v->fat_puf + (cl % 128) * 4, wert); v->fat_dirty = 1; return 0;
}

/* ───── Belegungstabelle (Bitmap) ───── */
static int bm_puf_holen(struct exfat_vol* v, uint32_t bit, uint32_t* off) {
    uint64_t byte = bit / 8; uint32_t ci = (uint32_t)(byte / v->cl_bytes);
    if (ci >= v->bm_cl_n) return -1;
    uint64_t sek = cl_sek(v, v->bm_cl[ci]) + (byte % v->cl_bytes) / SEK;
    if (v->bm_sek != sek) {
        if (v->bm_dirty) { if (sek_s(v, v->bm_sek, v->bm_puf)) return -1; v->bm_dirty = 0; }
        if (sek_l(v, sek, v->bm_puf)) { v->bm_sek = ~0ull; return -1; }
        v->bm_sek = sek;
    }
    *off = (uint32_t)(byte % SEK); return 0;
}
static int bm_belegt(struct exfat_vol* v, uint32_t cl) {
    uint32_t o, bit = cl - 2; if (bm_puf_holen(v, bit, &o)) return 1;
    return (v->bm_puf[o] >> (bit % 8)) & 1;
}
static void prozent_unbekannt(struct exfat_vol* v) {
    if (v->geschrieben) return;
    v->geschrieben = 1;
    uint8_t s[SEK]; if (sek_l(v, 0, s)) return;
    if (s[112] != 0xFF) { s[112] = 0xFF; sek_s(v, 0, s); }   /* Byte 112 zaehlt nicht zur Pruefsumme */
}
static int bm_setzen(struct exfat_vol* v, uint32_t cl, int belegt) {
    prozent_unbekannt(v);
    uint32_t o, bit = cl - 2; if (bm_puf_holen(v, bit, &o)) return -1;
    uint8_t m = (uint8_t)(1u << (bit % 8)), alt = v->bm_puf[o] & m;
    if (belegt && !alt) { v->bm_puf[o] |= m; v->frei--; }
    else if (!belegt && alt) { v->bm_puf[o] &= (uint8_t)~m; v->frei++; }
    v->bm_dirty = 1; return 0;
}
int exfat_sync(struct exfat_vol* v) {
    int r = 0;
    if (v->fat_dirty) { if (sek_s(v, v->fat_off + v->fat_sek, v->fat_puf)) r = -1; else v->fat_dirty = 0; }
    if (v->bm_dirty) { if (sek_s(v, v->bm_sek, v->bm_puf)) r = -1; else v->bm_dirty = 0; }
    return r;
}
/* freien Cluster belegen: bevorzugt "wunsch" (0 = egal); nur_wunsch = 1: genau diesen oder keinen */
static uint32_t cl_belegen(struct exfat_vol* v, uint32_t wunsch, int nur_wunsch) {
    if (wunsch >= 2 && wunsch < v->cl_anzahl + 2 && !bm_belegt(v, wunsch)) { bm_setzen(v, wunsch, 1); return wunsch; }
    if (nur_wunsch || !v->frei) return 0;
    uint32_t start = v->hinweis >= 2 && v->hinweis < v->cl_anzahl + 2 ? v->hinweis : 2;
    for (uint32_t k = 0; k < v->cl_anzahl; k++) {
        uint32_t cl = 2 + (start - 2 + k) % v->cl_anzahl;
        if (!bm_belegt(v, cl)) { bm_setzen(v, cl, 1); v->hinweis = cl + 1; return cl; }
    }
    return 0;
}

/* ───── Cluster eines Objekts ───── */
static uint32_t cl_von(struct exfat_vol* v, uint32_t erster, int ohne_fat, uint32_t k) {   /* k-ter Cluster (0-basiert), 0 = keiner */
    if (erster < 2) return 0;
    if (ohne_fat) { uint64_t c = (uint64_t)erster + k; return c < (uint64_t)v->cl_anzahl + 2 ? (uint32_t)c : 0; }
    uint32_t cl = erster, i = 0;
    if (v->k_erster == erster && v->k_index <= k && v->k_cl) { cl = v->k_cl; i = v->k_index; }
    while (i < k) { cl = fat_l(v, cl); if (cl < 2 || cl >= v->cl_anzahl + 2) return 0; i++; }
    v->k_erster = erster; v->k_index = k; v->k_cl = cl;
    return cl;
}
static void kette_vergessen(struct exfat_vol* v) { v->k_erster = 0; v->k_cl = 0; v->k_index = 0; }

/* ───── Eintraege eines Ordners ───── */
struct ort { uint32_t erster; int ohne_fat; uint64_t laenge; int wurzel; };
static struct ort ort_von(const struct exfat_obj* d) { struct ort o = { d->erster, d->ohne_fat, d->laenge, d->ist_wurzel }; return o; }
static struct ort ort_eltern(const struct exfat_obj* o) { struct ort r = { o->p_erster, o->p_ohne_fat, o->p_laenge, o->p_wurzel }; return r; }
static uint64_t ein_sektor(struct exfat_vol* v, const struct ort* d, uint32_t idx, uint32_t* off) {   /* 0 = hinter dem Ende */
    uint64_t byte = (uint64_t)idx * 32;
    if (!d->wurzel && d->laenge && byte >= d->laenge) return 0;
    uint32_t cl = cl_von(v, d->erster, d->ohne_fat, (uint32_t)(byte / v->cl_bytes));
    if (!cl) return 0;
    *off = (uint32_t)(byte % SEK);
    return cl_sek(v, cl) + (byte % v->cl_bytes) / SEK;
}
static int ein_l(struct exfat_vol* v, const struct ort* d, uint32_t idx, uint8_t* e) {   /* 1 = gelesen, 0 = Ende, -1 Fehler */
    uint32_t off; uint64_t s = ein_sektor(v, d, idx, &off); if (!s) return 0;
    if (v->dir_sek != s) { if (sek_l(v, s, v->dir_puf)) { v->dir_sek = ~0ull; return -1; } v->dir_sek = s; }
    mcpy(e, v->dir_puf + off, 32); return 1;
}
static int ein_s(struct exfat_vol* v, const struct ort* d, uint32_t idx, const uint8_t* e) {
    uint32_t off; uint64_t s = ein_sektor(v, d, idx, &off); if (!s) return -1;
    if (v->dir_sek != s) { if (sek_l(v, s, v->dir_puf)) { v->dir_sek = ~0ull; return -1; } v->dir_sek = s; }
    mcpy(v->dir_puf + off, e, 32);
    return sek_s(v, s, v->dir_puf);
}
static uint16_t satz_pruefsumme(const uint8_t* satz, int n) {
    uint16_t s = 0;
    for (int i = 0; i < n * 32; i++) { if (i == 2 || i == 3) continue; s = (uint16_t)(((s & 1) ? 0x8000 : 0) + (s >> 1) + satz[i]); }
    return s;
}
static uint16_t name_hash(const struct exfat_vol* v, const uint16_t* n, int l) {
    uint16_t h = 0;
    for (int i = 0; i < l; i++) { uint16_t c = gross(v, n[i]); h = (uint16_t)(((h & 1) ? 0x8000 : 0) + (h >> 1) + (c & 0xFF)); h = (uint16_t)(((h & 1) ? 0x8000 : 0) + (h >> 1) + (c >> 8)); }
    return h;
}

/* Eintragssatz ab idx lesen (File + Stream + Namen, hoechstens 19 Eintraege) */
#define SATZ_MAX 19
static int satz_l(struct exfat_vol* v, const struct ort* d, uint32_t idx, uint8_t* satz, int* n) {
    if (ein_l(v, d, idx, satz) != 1 || satz[0] != 0x85) return -1;
    int sek = satz[1]; if (sek < 2 || sek + 1 > SATZ_MAX) return -1;
    for (int i = 1; i <= sek; i++) if (ein_l(v, d, idx + (uint32_t)i, satz + i * 32) != 1) return -1;
    /* Unvollstaendiger Satz (Stromausfall beim Anlegen): nicht als Datei zeigen, sonst verdeckt er Nachfolger */
    int namen = 0;
    for (int i = 1; i <= sek; i++) { uint8_t t = satz[i * 32]; if ((t & 0xC0) != 0xC0) return -1; if (t == 0xC1) namen++; }
    if (satz[32] != 0xC0 || !satz[35] || namen < (satz[35] + 14) / 15) return -1;
    *n = sek + 1; return 0;
}
/* Die Eintraege eines Satzes schreiben, die im selben Sektor liegen: ein Sektor = ein Schreibvorgang */
static int satz_sektor_s(struct exfat_vol* v, const struct ort* d, uint32_t idx, const uint8_t* satz, int von, int bis) {
    uint32_t off; uint64_t s = ein_sektor(v, d, idx + (uint32_t)von, &off); if (!s) return -1;
    if (v->dir_sek != s) { if (sek_l(v, s, v->dir_puf)) { v->dir_sek = ~0ull; return -1; } v->dir_sek = s; }
    mcpy(v->dir_puf + off, satz + von * 32, (uint32_t)(bis - von) * 32);
    return sek_s(v, s, v->dir_puf);
}
/* rueckwaerts = 1 (neuer Satz): der Sektor mit dem ersten Eintrag kommt zuletzt, erst dann gilt der Satz.
 * rueckwaerts = 0 (Loeschen): er kommt zuerst, damit gilt der Satz sofort nicht mehr. */
static int satz_schreiben(struct exfat_vol* v, const struct ort* d, uint32_t idx, const uint8_t* satz, int n, int rueckwaerts) {
    int grenze[SATZ_MAX + 1], g = 0; uint64_t vorher = 0;
    for (int i = 0; i < n; i++) {
        uint32_t off; uint64_t s = ein_sektor(v, d, idx + (uint32_t)i, &off); if (!s) return -1;
        if (i == 0 || s != vorher) grenze[g++] = i;
        vorher = s;
    }
    grenze[g] = n;
    for (int k = 0; k < g; k++) {
        int j = rueckwaerts ? g - 1 - k : k;
        if (satz_sektor_s(v, d, idx, satz, grenze[j], grenze[j + 1])) return -1;
    }
    return 0;
}
static int satz_s(struct exfat_vol* v, const struct ort* d, uint32_t idx, uint8_t* satz, int n) {
    s16(satz + 2, satz_pruefsumme(satz, n));
    return satz_schreiben(v, d, idx, satz, n, 1);
}
static void obj_aus_satz(struct exfat_obj* o, const uint8_t* satz, const struct ort* eltern, uint32_t idx) {
    const uint8_t* st = satz + 32;
    o->attr = (uint8_t)le16(satz + 4);
    o->erster = le32(st + 20); o->laenge = le64(st + 24); o->ohne_fat = (st[1] & 2) != 0; o->ist_wurzel = 0;
    o->gueltig = le64(st + 8); if (o->gueltig > o->laenge || (o->attr & 0x10)) o->gueltig = o->laenge;
    uint32_t mod = le32(satz + 12); o->datum = (uint16_t)(mod >> 16); o->zeit = (uint16_t)mod;
    o->p_erster = eltern->erster; o->p_ohne_fat = eltern->ohne_fat; o->p_laenge = eltern->laenge; o->p_wurzel = eltern->wurzel; o->index = idx;
}
/* Namen im System: UTF-8 ab U+0100, ein Byte (Latin-1) darunter (wie fat32.c und die Oberflaeche). */
static int xn_nach_u16(const char* s, uint16_t* o, int max) {
    int n = 0;
    for (int i = 0; s[i]; ) {
        unsigned char c = (unsigned char)s[i]; uint32_t cp = c; int l = 1;
        if (c >= 0xC2 && c <= 0xF4) {
            int need = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2; uint32_t v = c & (need == 2 ? 0x1F : need == 3 ? 0x0F : 0x07); int k = 1;
            for (; k < need; k++) { unsigned char d = (unsigned char)s[i + k]; if ((d & 0xC0) != 0x80) break; v = (v << 6) | (d & 0x3F); }
            if (k == need && v >= 0x100 && v <= 0x10FFFF && !(v >= 0xD800 && v <= 0xDFFF)) { cp = v; l = need; }
        }
        i += l;
        if (cp >= 0x10000) { if (n + 2 > max) break; cp -= 0x10000; o[n++] = (uint16_t)(0xD800 | (cp >> 10)); o[n++] = (uint16_t)(0xDC00 | (cp & 0x3FF)); }
        else { if (n + 1 > max) break; o[n++] = (uint16_t)cp; }
    }
    return n;
}
static int xn_von_u16(const uint16_t* u, int n, char* out, int max) {
    int o = 0;
    for (int i = 0; i < n; i++) {
        uint32_t cp = u[i];
        if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < n && u[i + 1] >= 0xDC00 && u[i + 1] < 0xE000) { cp = 0x10000 + ((cp - 0xD800) << 10) + (u[i + 1] - 0xDC00); i++; }
        char t[4]; int l;
        if (cp < 0x100) { t[0] = (char)cp; l = 1; }
        else if (cp < 0x800) { t[0] = (char)(0xC0 | (cp >> 6)); t[1] = (char)(0x80 | (cp & 63)); l = 2; }
        else if (cp < 0x10000) { t[0] = (char)(0xE0 | (cp >> 12)); t[1] = (char)(0x80 | ((cp >> 6) & 63)); t[2] = (char)(0x80 | (cp & 63)); l = 3; }
        else { t[0] = (char)(0xF0 | (cp >> 18)); t[1] = (char)(0x80 | ((cp >> 12) & 63)); t[2] = (char)(0x80 | ((cp >> 6) & 63)); t[3] = (char)(0x80 | (cp & 63)); l = 4; }
        if (o + l > max) break;
        for (int k = 0; k < l; k++) out[o++] = t[k];
    }
    return o;
}
static int name_aus_satz(const uint8_t* satz, int n, char* out, int max) {
    int l = satz[32 + 3], k = 0; uint16_t u[255];
    for (int e = 2; e < n && k < l; e++) {
        if (satz[e * 32] != 0xC1) break;
        for (int c = 0; c < 15 && k < l; c++, k++) { uint16_t z = le16(satz + e * 32 + 2 + c * 2); if (k < 255) u[k] = z; }
    }
    if (max) { int o = xn_von_u16(u, k < 255 ? k : 255, out, max - 1); out[o] = 0; }
    return k;
}
static int name_gleich(const struct exfat_vol* v, const uint8_t* satz, int n, const char* name) {
    int l = satz[32 + 3], k = 0; uint16_t nu[255]; int nl = xn_nach_u16(name, nu, 255);
    if (nl != l) return 0;
    for (int e = 2; e < n && k < l; e++) {
        if (satz[e * 32] != 0xC1) return 0;
        for (int c = 0; c < 15 && k < l; c++, k++) {
            uint16_t z = le16(satz + e * 32 + 2 + c * 2);
            if (gross(v, z) != gross(v, nu[k])) return 0;
        }
    }
    return k == l;
}

/* ───── Einhaengen ───── */
void exfat_nur_lesen_setzen(struct exfat_vol* v, int an) { if (v) v->nur_lesen = an ? 1 : 0; }
int  exfat_nur_lesen(const struct exfat_vol* v) { return v ? v->nur_lesen : 1; }
int exfat_ist_exfat(const uint8_t* s) {
    const char* k = "EXFAT   "; for (int i = 0; i < 8; i++) if (s[3 + i] != (uint8_t)k[i]) return 0;
    return s[510] == 0x55 && s[511] == 0xAA;
}
int exfat_mounten(int drive, uint64_t lba, struct exfat_vol** out) {
    uint8_t s[SEK]; *out = 0;
    if (ex_lesen(drive, lba, 1, s) || !exfat_ist_exfat(s)) return -1;
    /* Sektorgroesse des Dateisystems 512..4096 Byte (BytesPerSectorShift 9..12). Die Plattenschicht arbeitet in
     * 512-Byte-Sektoren: alle Angaben werden beim Einhaengen in 512er-Einheiten umgerechnet. */
    if (s[108] < 9 || s[108] > 12) return -1;
    if (s[110] != 1 && s[110] != 2) return -1;   /* eine FAT oder zwei (TexFAT) */
    uint32_t f = (uint32_t)s[108] - 9;
    struct exfat_vol* v = ex_alloc(sizeof *v); if (!v) return -1;
    v->drive = drive; v->lba = lba; v->laenge = le64(s + 72) << f;
    v->fat_off = le32(s + 80) << f; v->fat_len = le32(s + 84) << f; v->heap_off = le32(s + 88) << f; v->cl_anzahl = le32(s + 92); v->wurzel_cl = le32(s + 96);
    v->cl_shift = s[109] + f; v->spc = 1u << v->cl_shift; v->cl_bytes = SEK << v->cl_shift;
    v->fat_sek = 0xFFFFFFFFu; v->bm_sek = ~0ull; v->dir_sek = ~0ull;
    if (v->cl_shift > 16 || v->cl_anzahl < 1 || v->wurzel_cl < 2) { ex_frei(v); return -1; }
    /* TexFAT: zweite FAT liegt direkt hinter der ersten; benutzt (und beschrieben) wird die aktive */
    if (s[110] == 2) { v->aktive_fat = le16(s + 106) & 1; if (v->aktive_fat) v->fat_off += v->fat_len; }
    for (int c = 0; c < 256; c++) v->up[c] = (uint16_t)((c >= 'a' && c <= 'z') ? c - 32 : c);   /* bis die Tabelle gelesen ist */
    /* Bitmap (zur aktiven FAT passend) und Grossschreib-Tabelle im Stammordner suchen */
    struct ort w = { v->wurzel_cl, 0, 0, 1 }; uint8_t e[32]; uint32_t bm_erster = 0, up_erster = 0; uint64_t up_laenge = 0;
    for (uint32_t i = 0; ; i++) {
        int r = ein_l(v, &w, i, e); if (r != 1 || e[0] == 0) break;
        if (e[0] == 0x81 && (e[1] & 1) == (uint8_t)v->aktive_fat && !bm_erster) { bm_erster = le32(e + 20); v->bm_laenge = le64(e + 24); }
        if (e[0] == 0x82 && !up_erster) { up_erster = le32(e + 20); up_laenge = le64(e + 24); }
    }
    if (bm_erster < 2) { ex_frei(v); return -1; }
    if (up_erster >= 2 && up_laenge >= 2) {   /* fuer Zeichen 0..255 reichen die ersten 512 Eintraege sicher */
        uint32_t n = up_laenge > 1024 ? 512 : (uint32_t)(up_laenge / 2);
        uint16_t* t = ex_alloc(1024 + SEK);
        if (t) {
            uint8_t* b8 = (uint8_t*)t; int ok = 1;
            for (uint32_t k = 0; k * SEK < n * 2 && ok; k++) {
                uint32_t cl = cl_von(v, up_erster, 0, (k * SEK) / v->cl_bytes);
                if (!cl || sek_l(v, cl_sek(v, cl) + ((k * SEK) % v->cl_bytes) / SEK, b8 + k * SEK)) ok = 0;
            }
            if (ok) { for (uint32_t i = 0; i < n; i++) t[i] = le16(b8 + i * 2); up_auspacken(v->up, t, n); }
            ex_frei(t);
            kette_vergessen(v);
        }
    }
    uint32_t cl = bm_erster; uint64_t noetig = (v->bm_laenge + v->cl_bytes - 1) / v->cl_bytes;
    while (v->bm_cl_n < noetig && v->bm_cl_n < MAX_BM_CL && cl >= 2 && cl < v->cl_anzahl + 2) { v->bm_cl[v->bm_cl_n++] = cl; cl = fat_l(v, cl); }
    if (v->bm_cl_n < noetig) { ex_frei(v); return -1; }
    /* freie Cluster zaehlen */
    uint32_t belegt = 0; uint8_t* b = ex_alloc(SEK); if (!b) { ex_frei(v); return -1; }
    for (uint32_t bit = 0; bit < v->cl_anzahl; bit += SEK * 8) {
        uint32_t o; if (bm_puf_holen(v, bit, &o)) break;
        for (uint32_t j = 0; j < SEK && bit + j * 8 < v->cl_anzahl; j++) { uint8_t x = v->bm_puf[j]; for (int q = 0; q < 8 && bit + j * 8 + (uint32_t)q < v->cl_anzahl; q++) belegt += (x >> q) & 1; }
    }
    ex_frei(b);
    v->frei = v->cl_anzahl - belegt; v->hinweis = 2;
    *out = v; return 0;
}
void exfat_freigeben(struct exfat_vol* v) { if (v) { exfat_sync(v); ex_frei(v); } }
uint32_t exfat_cluster_bytes(struct exfat_vol* v) { return v->cl_bytes; }
int exfat_platz(struct exfat_vol* v, uint64_t* gesamt, uint64_t* frei) {
    if (gesamt) *gesamt = (uint64_t)v->cl_anzahl * v->cl_bytes;
    if (frei) *frei = (uint64_t)v->frei * v->cl_bytes;
    return 0;
}
int exfat_stammordner(struct exfat_vol* v, struct exfat_obj* o) {
    mset(o, 0, sizeof *o); o->erster = v->wurzel_cl; o->ist_wurzel = 1; o->attr = 0x10; return 0;
}
int exfat_bezeichnung(struct exfat_vol* v, char* out, int max) {
    struct ort w = { v->wurzel_cl, 0, 0, 1 }; uint8_t e[32]; if (max) out[0] = 0;
    for (uint32_t i = 0; ; i++) {
        if (ein_l(v, &w, i, e) != 1 || e[0] == 0) return -1;
        if (e[0] == 0x83) { int n = e[1] > 11 ? 11 : e[1], k = 0; for (; k < n && k < max - 1; k++) { uint16_t z = le16(e + 2 + k * 2); out[k] = z < 256 ? (char)z : '_'; } out[k] = 0; return 0; }
    }
}

/* ───── Suchen und Auflisten ───── */
int exfat_naechster(struct exfat_vol* v, const struct exfat_obj* ordner, uint32_t* zustand, char* name, int max, struct exfat_obj* o) {
    struct ort d = ort_von(ordner); uint8_t satz[SATZ_MAX * 32];
    for (;;) {
        uint32_t i = *zustand; int r = ein_l(v, &d, i, satz);
        if (r != 1 || satz[0] == 0) return -1;
        if (satz[0] != 0x85) { (*zustand)++; continue; }
        int n; if (satz_l(v, &d, i, satz, &n)) { (*zustand)++; continue; }
        *zustand = i + (uint32_t)n;
        if (satz[32] != 0xC0) continue;
        name_aus_satz(satz, n, name, max);
        if (o) obj_aus_satz(o, satz, &d, i);
        return 0;
    }
}
int exfat_im_ordner(struct exfat_vol* v, const struct exfat_obj* ordner, const char* name, struct exfat_obj* o) {
    struct ort d = ort_von(ordner); uint8_t satz[SATZ_MAX * 32];
    uint16_t nm[255]; int l = xn_nach_u16(name, nm, 255);
    uint16_t h = name_hash(v, nm, l);
    int hash_pruefen = 1;
    for (uint32_t i = 0; ; ) {
        int r = ein_l(v, &d, i, satz);
        if (r != 1 || satz[0] == 0) return -1;
        if (satz[0] != 0x85) { i++; continue; }
        int n; if (satz_l(v, &d, i, satz, &n)) { i++; continue; }
        if (satz[32] == 0xC0 && satz[32 + 3] == l && (!hash_pruefen || le16(satz + 32 + 4) == h) && name_gleich(v, satz, n, name)) { obj_aus_satz(o, satz, &d, i); return 0; }
        i += (uint32_t)n;
    }
}
int exfat_suchen(struct exfat_vol* v, const char* pfad, struct exfat_obj* o) {
    exfat_stammordner(v, o);
    const char* p = pfad;
    while (*p) {
        while (*p == '\\' || *p == '/') p++;
        if (!*p) break;
        char teil[256]; int l = 0;
        while (*p && *p != '\\' && *p != '/' && l < 255) teil[l++] = *p++;
        teil[l] = 0;
        if (!(o->attr & 0x10)) return -1;
        struct exfat_obj k; if (exfat_im_ordner(v, o, teil, &k)) return -1;
        *o = k;
    }
    return 0;
}

/* ───── Eintragssatz eines Objekts aktualisieren (Laenge, erster Cluster, Zeit) ───── */
static int satz_auffrischen(struct exfat_vol* v, struct exfat_obj* o, int zeit_setzen) {
    if (o->ist_wurzel) return 0;
    struct ort d = ort_eltern(o); uint8_t satz[SATZ_MAX * 32]; int n;
    if (satz_l(v, &d, o->index, satz, &n)) return -1;
    uint8_t* st = satz + 32;
    st[1] = (uint8_t)(1 | (o->ohne_fat ? 2 : 0));
    if (o->gueltig > o->laenge || (o->attr & 0x10)) o->gueltig = o->laenge;   /* Ordner: immer gleich */
    s32(st + 20, o->erster); s64(st + 24, o->laenge); s64(st + 8, o->gueltig);   /* DataLength, ValidDataLength */
    if (zeit_setzen) { uint16_t dt, zt; ex_jetzt(&dt, &zt); s32(satz + 12, ((uint32_t)dt << 16) | zt); s32(satz + 16, ((uint32_t)dt << 16) | zt); satz[21] = 0; satz[23] = 0; o->datum = dt; o->zeit = zt; }
    return satz_s(v, &d, o->index, satz, n);
}

/* Lage eines Objekts frisch aus seinem Eintragssatz lesen (eine andere Kopie kann ihn vergroessert haben) */
static int obj_auffrischen(struct exfat_vol* v, struct exfat_obj* o) {
    if (o->ist_wurzel) return 0;
    struct ort d = ort_eltern(o); uint8_t satz[SATZ_MAX * 32]; int n;
    if (satz_l(v, &d, o->index, satz, &n) || satz[32] != 0xC0) return -1;
    const uint8_t* st = satz + 32;
    o->erster = le32(st + 20); o->laenge = le64(st + 24); o->ohne_fat = (st[1] & 2) != 0;
    o->gueltig = le64(st + 8); if (o->gueltig > o->laenge || (o->attr & 0x10)) o->gueltig = o->laenge;
    return 0;
}
/* Kette: zusammenhaengende Cluster in eine FAT-Kette umwandeln (wenn der naechste nicht frei ist) */
static int kette_umwandeln(struct exfat_vol* v, struct exfat_obj* o, uint32_t anzahl) {
    for (uint32_t k = 0; k < anzahl; k++) if (fat_s(v, o->erster + k, k + 1 < anzahl ? o->erster + k + 1 : EOC)) return -1;
    o->ohne_fat = 0; kette_vergessen(v); return 0;
}
/* Objekt auf mindestens "anzahl" Cluster bringen (neue Cluster werden genullt, wenn nullen) */
static int cl_anhaengen(struct exfat_vol* v, struct exfat_obj* o, uint32_t vorhanden, uint32_t anzahl, int nullen) {
    uint8_t* null = 0;
    if (nullen) { null = ex_alloc(SEK); if (!null) return -1; }
    int r = 0;
    for (uint32_t k = vorhanden; k < anzahl; k++) {
        uint32_t neu;
        if (k == 0) { neu = cl_belegen(v, 0, 0); if (!neu) { r = -1; break; } o->erster = neu; o->ohne_fat = 1; }
        else {
            uint32_t letzter = cl_von(v, o->erster, o->ohne_fat, k - 1);
            if (!letzter) { r = -1; break; }
            neu = cl_belegen(v, letzter + 1, o->ohne_fat);
            if (!neu && o->ohne_fat) { if (kette_umwandeln(v, o, k)) { r = -1; break; } neu = cl_belegen(v, letzter + 1, 0); }
            if (!neu) { r = -1; break; }
            if (!o->ohne_fat) { if (fat_s(v, letzter, neu) || fat_s(v, neu, EOC)) { r = -1; break; } }
            else if (neu != letzter + 1) { r = -1; break; }
        }
        if (!o->ohne_fat && k == 0) fat_s(v, neu, EOC);
        if (k == 0) { /* bleibt zusammenhaengend, FAT unbenutzt */ }
        if (nullen) for (uint32_t s = 0; s < v->spc; s++) if (sek_s(v, cl_sek(v, neu) + s, null)) { r = -1; break; }
        if (r) break;
    }
    if (null) ex_frei(null);
    kette_vergessen(v);
    return r;
}

/* ───── Lesen/Schreiben ───── */
int exfat_lesen(struct exfat_vol* v, const struct exfat_obj* o, uint64_t pos, void* buf, uint32_t n) {
    if (pos >= o->laenge) return 0;
    if (pos + n > o->laenge) n = (uint32_t)(o->laenge - pos);
    uint32_t gesamt = n;
    /* Hinter ValidDataLength steht kein gueltiger Inhalt (z. B. vorab reservierter Platz): dort Nullen liefern */
    uint64_t g = (o->attr & 0x10) ? o->laenge : o->gueltig;
    if (pos >= g) { mset(buf, 0, n); return (int)n; }
    if (pos + n > g) { uint32_t echt = (uint32_t)(g - pos); mset((uint8_t*)buf + echt, 0, n - echt); n = echt; }
    uint8_t* z = buf; uint32_t fertig = 0; uint8_t s[SEK];
    while (fertig < n) {
        uint64_t p = pos + fertig;
        uint32_t cl = cl_von(v, o->erster, o->ohne_fat, (uint32_t)(p / v->cl_bytes)); if (!cl) return -1;
        uint32_t im_cl = (uint32_t)(p % v->cl_bytes);
        uint64_t sek = cl_sek(v, cl) + im_cl / SEK; uint32_t off = im_cl % SEK;
        uint32_t rest = n - fertig;
        if (off == 0 && rest >= SEK) {   /* ganze Sektoren am Stueck bis zum Clusterende, ueber den Zwischenpuffer */
            uint32_t ns = rest / SEK, bis_ende = (v->cl_bytes - im_cl) / SEK; if (ns > 64) ns = 64;
            /* Folgen die naechsten Cluster unmittelbar, gehoeren sie in denselben Auftrag (sonst bei kleinen Clustern
             * tausende Einzelzugriffe: ein 46-MB-Kernel brauchte so im Bootmanager ueber eine Minute). */
            for (uint32_t k = (uint32_t)(p / v->cl_bytes), weiter = 1; bis_ende < ns && cl_von(v, o->erster, o->ohne_fat, k + weiter) == cl + weiter; weiter++)
                bis_ende += v->cl_bytes / SEK;
            if (ns > bis_ende) ns = bis_ende;
            if (ex_lesen(v->drive, v->lba + sek, ns, v->zwischen)) return -1;
            mcpy(z + fertig, v->zwischen, ns * SEK);
            fertig += ns * SEK; continue;
        }
        if (sek_l(v, sek, s)) return -1;
        uint32_t k = SEK - off; if (k > rest) k = rest;
        mcpy(z + fertig, s + off, k); fertig += k;
    }
    return (int)gesamt;
}
static int roh_schreiben(struct exfat_vol* v, struct exfat_obj* o, uint64_t pos, const uint8_t* q, uint32_t n) {   /* Cluster vorhanden; q = 0: Nullen */
    uint8_t s[SEK]; uint32_t fertig = 0;
    while (fertig < n) {
        uint64_t p = pos + fertig;
        uint32_t cl = cl_von(v, o->erster, o->ohne_fat, (uint32_t)(p / v->cl_bytes)); if (!cl) return -1;
        uint32_t im_cl = (uint32_t)(p % v->cl_bytes);
        uint64_t sek = cl_sek(v, cl) + im_cl / SEK; uint32_t off = im_cl % SEK, rest = n - fertig;
        if (off == 0 && rest >= SEK && !q) {   /* Nullen: ganze Sektoren aus dem Nullpuffer */
            uint32_t ns = rest / SEK, bis_ende = (v->cl_bytes - im_cl) / SEK; if (ns > bis_ende) ns = bis_ende; if (ns > 64) ns = 64;
            if (ex_schreiben_z(v->drive, v->lba + sek, ns, v->null64)) return -1;
            fertig += ns * SEK; continue;
        }
        if (off == 0 && rest >= SEK && q) {   /* ueber den Zwischenpuffer, siehe struct exfat_vol */
            uint32_t ns = rest / SEK, bis_ende = (v->cl_bytes - im_cl) / SEK; if (ns > bis_ende) ns = bis_ende; if (ns > 64) ns = 64;
            mcpy(v->zwischen, q + fertig, ns * SEK);
            if (ex_schreiben_z(v->drive, v->lba + sek, ns, v->zwischen)) return -1;
            fertig += ns * SEK; continue;
        }
        uint32_t k = SEK - off; if (k > rest) k = rest;
        if (k < SEK) { if (sek_l(v, sek, s)) return -1; }
        if (q) mcpy(s + off, q + fertig, k); else mset(s + off, 0, k);
        if (sek_s(v, sek, s)) return -1;
        fertig += k;
    }
    return 0;
}
int exfat_schreiben(struct exfat_vol* v, struct exfat_obj* o, uint64_t pos, const void* buf, uint32_t n) {
    if (v->nur_lesen) return -1;
    if (o->attr & 0x10) return -1;
    if (!n) return 0;
    if (obj_auffrischen(v, o)) return -1;
    uint64_t ende = pos + n, alt = o->laenge;
    uint32_t vorhanden = (uint32_t)((alt + v->cl_bytes - 1) / v->cl_bytes), noetig = (uint32_t)((ende + v->cl_bytes - 1) / v->cl_bytes);
    if (!o->erster) vorhanden = 0;
    if (noetig > vorhanden && cl_anhaengen(v, o, vorhanden, noetig, 0)) { exfat_sync(v); return -1; }
    (void)alt;
    /* Schreiben hinter ValidDataLength: der Bereich dazwischen muss gueltig (= genullt) werden */
    for (uint64_t p = o->gueltig; p < pos; ) {   /* Luecke mit Nullen (in Stuecken, kann ueber 4 GB sein) */
        uint64_t k = pos - p; if (k > EX_LUECKE) k = EX_LUECKE;
        if (roh_schreiben(v, o, p, 0, (uint32_t)k)) return -1;
        p += k;
    }
    if (roh_schreiben(v, o, pos, buf, n)) return -1;
    if (ende > o->laenge) o->laenge = ende;
    if (ende > o->gueltig) o->gueltig = ende;
    exfat_sync(v);
    if (satz_auffrischen(v, o, 1)) return -1;
    return (int)n;
}
static void kette_freigeben(struct exfat_vol* v, uint32_t erster, int ohne_fat, uint32_t anzahl) {
    if (erster < 2) return;
    if (ohne_fat) { for (uint32_t k = 0; k < anzahl; k++) bm_setzen(v, erster + k, 0); }
    else { uint32_t cl = erster; for (uint32_t k = 0; k < v->cl_anzahl && cl >= 2 && cl < v->cl_anzahl + 2; k++) { uint32_t n = fat_l(v, cl); bm_setzen(v, cl, 0); fat_s(v, cl, 0); cl = n; } }
    kette_vergessen(v);
}
/* Laenge setzen: kuerzer gibt Cluster frei; laenger belegt Cluster OHNE sie zu beschreiben - ValidDataLength bleibt,
 * gelesen wird dort Null (schnelles Vergroessern, z. B. SetEndOfFile/Vorab-Reservierung grosser Downloads). */
int exfat_laenge_setzen(struct exfat_vol* v, struct exfat_obj* o, uint64_t neu) {
    if (v->nur_lesen) return -1;
    if (o->attr & 0x10) return -1;
    if (obj_auffrischen(v, o)) return -1;
    if (neu == o->laenge) return 0;
    if (neu > o->laenge) {
        uint32_t vorhanden = o->erster ? (uint32_t)((o->laenge + v->cl_bytes - 1) / v->cl_bytes) : 0;
        uint32_t noetig = (uint32_t)((neu + v->cl_bytes - 1) / v->cl_bytes);
        if ((uint64_t)(noetig - vorhanden) > v->frei) return -1;
        if (noetig > vorhanden && cl_anhaengen(v, o, vorhanden, noetig, 0)) { exfat_sync(v); return -1; }
        o->laenge = neu; exfat_sync(v);
        return satz_auffrischen(v, o, 1);
    }
    return exfat_kuerzen(v, o, neu);
}
int exfat_kuerzen(struct exfat_vol* v, struct exfat_obj* o, uint64_t neu) {
    if (v->nur_lesen) return -1;
    if (neu >= o->laenge) return 0;
    if (o->gueltig > neu) o->gueltig = neu;
    uint32_t alt_cl = (uint32_t)((o->laenge + v->cl_bytes - 1) / v->cl_bytes), neu_cl = (uint32_t)((neu + v->cl_bytes - 1) / v->cl_bytes);
    if (o->erster >= 2) {
        if (neu_cl == 0) { kette_freigeben(v, o->erster, o->ohne_fat, alt_cl); o->erster = 0; o->ohne_fat = 0; }
        else if (o->ohne_fat) { for (uint32_t k = neu_cl; k < alt_cl; k++) bm_setzen(v, o->erster + k, 0); }
        else { uint32_t letzter = cl_von(v, o->erster, 0, neu_cl - 1); uint32_t rest = fat_l(v, letzter); fat_s(v, letzter, EOC); kette_freigeben(v, rest, 0, 0); }
    }
    o->laenge = neu; exfat_sync(v);
    return satz_auffrischen(v, o, 1);
}

/* ───── Anlegen ───── */
/* freien Platz fuer n Eintraege im Ordner finden (ggf. Ordner vergroessern). Index -> *idx */
static int platz_finden(struct exfat_vol* v, struct exfat_obj* ordner, int n, uint32_t* idx, int darf_wachsen) {
    struct ort d = ort_von(ordner); uint8_t e[32]; uint32_t lauf = 0, start = 0;
    for (uint32_t i = 0; ; i++) {
        int r = ein_l(v, &d, i, e);
        if (r < 0) return -1;
        if (r == 0) {   /* Ordnerende: um einen Cluster vergroessern */
            if (!darf_wachsen) return -1;
            uint32_t vorhanden = ordner->ist_wurzel ? 0 : (uint32_t)(ordner->laenge / v->cl_bytes);
            if (ordner->ist_wurzel) { uint32_t cl = ordner->erster; vorhanden = 1; while ((cl = fat_l(v, cl)) >= 2 && cl < v->cl_anzahl + 2) vorhanden++; }
            if (ordner->ist_wurzel) {   /* Stammordner: immer FAT-Kette */
                uint32_t letzter = cl_von(v, ordner->erster, 0, vorhanden - 1), neu = cl_belegen(v, letzter + 1, 0);
                uint8_t z[SEK]; mset(z, 0, SEK);
                if (!neu || fat_s(v, letzter, neu) || fat_s(v, neu, EOC)) return -1;
                for (uint32_t s = 0; s < v->spc; s++) if (sek_s(v, cl_sek(v, neu) + s, z)) return -1;
                kette_vergessen(v);
            } else {
                if (cl_anhaengen(v, ordner, vorhanden, vorhanden + 1, 1)) return -1;
                ordner->laenge += v->cl_bytes; ordner->gueltig = ordner->laenge;
                exfat_sync(v);
                if (satz_auffrischen(v, ordner, 0)) return -1;
            }
            exfat_sync(v);
            d = ort_von(ordner); v->dir_sek = ~0ull;
            if (!lauf) start = i;
            i--; continue;   /* gleichen Index erneut lesen (jetzt vorhanden) */
        }
        if (e[0] < 0x80) { if (!lauf) start = i; lauf++; if ((int)lauf >= n) { *idx = start; return 0; } }
        else lauf = 0;
    }
}
static int satz_bauen(const struct exfat_vol* v, uint8_t* satz, const char* name, uint8_t attr, struct exfat_obj* o) {
    uint16_t nm[255]; int l = xn_nach_u16(name, nm, 255);
    if (!l) return -1;
    int nn = (l + 14) / 15, n = 2 + nn;
    mset(satz, 0, (uint32_t)n * 32);
    satz[0] = 0x85; satz[1] = (uint8_t)(n - 1); s16(satz + 4, attr);
    uint16_t dt, zt; ex_jetzt(&dt, &zt); uint32_t ts = ((uint32_t)dt << 16) | zt;
    s32(satz + 8, ts); s32(satz + 12, ts); s32(satz + 16, ts);
    uint8_t* st = satz + 32; st[0] = 0xC0; st[1] = (uint8_t)(1 | (o->ohne_fat ? 2 : 0)); st[3] = (uint8_t)l; s16(st + 4, name_hash(v, nm, l));
    o->gueltig = o->laenge;
    s64(st + 8, o->laenge); s32(st + 20, o->erster); s64(st + 24, o->laenge);
    for (int e = 0; e < nn; e++) { uint8_t* q = satz + (2 + e) * 32; q[0] = 0xC1; for (int c = 0; c < 15; c++) { int k = e * 15 + c; s16(q + 2 + c * 2, k < l ? nm[k] : 0); } }
    o->datum = dt; o->zeit = zt;
    return n;
}
static int name_gueltig(const char* n) {
    if (!n[0]) return 0;
    for (const char* p = n; *p; p++) { uint8_t c = (uint8_t)*p; if (c < 0x20 || c == '"' || c == '*' || c == '/' || c == ':' || c == '<' || c == '>' || c == '?' || c == '\\' || c == '|') return 0; }
    return 1;
}
int exfat_anlegen(struct exfat_vol* v, const struct exfat_obj* ordner_c, const char* name, int ist_ordner, struct exfat_obj* neu) {
    if (v->nur_lesen) return -1;
    struct exfat_obj ordner = *ordner_c, x;
    if (!(ordner.attr & 0x10) || !name_gueltig(name)) return -1;
    if (obj_auffrischen(v, &ordner)) return -1;
    if (exfat_im_ordner(v, &ordner, name, &x) == 0) return -1;   /* gibt es schon */
    struct exfat_obj o; mset(&o, 0, sizeof o); o.attr = ist_ordner ? 0x10 : 0x20;
    if (ist_ordner) {   /* ein genullter Cluster, als FAT-Kette (wie Windows bei Ordnern) */
        uint32_t cl = cl_belegen(v, 0, 0); uint8_t z[SEK]; mset(z, 0, SEK);
        if (!cl || fat_s(v, cl, EOC)) return -1;
        for (uint32_t s = 0; s < v->spc; s++) if (sek_s(v, cl_sek(v, cl) + s, z)) return -1;
        o.erster = cl; o.ohne_fat = 0; o.laenge = v->cl_bytes; o.gueltig = o.laenge;
    }
    uint8_t satz[SATZ_MAX * 32]; int n = satz_bauen(v, satz, name, o.attr, &o); if (n < 0) return -1;
    uint32_t idx; if (platz_finden(v, &ordner, n, &idx, 1)) { exfat_sync(v); return -1; }
    struct ort d = ort_von(&ordner);
    exfat_sync(v);
    if (satz_s(v, &d, idx, satz, n)) return -1;
    o.p_erster = d.erster; o.p_ohne_fat = d.ohne_fat; o.p_laenge = d.laenge; o.p_wurzel = d.wurzel; o.index = idx;
    if (neu) *neu = o;
    return 0;
}
static int satz_loeschen(struct exfat_vol* v, const struct exfat_obj* o) {
    struct ort d = ort_eltern(o); uint8_t satz[SATZ_MAX * 32]; int n;
    if (satz_l(v, &d, o->index, satz, &n)) return -1;
    for (int i = 0; i < n; i++) satz[i * 32] &= 0x7F;
    return satz_schreiben(v, &d, o->index, satz, n, 0);
}
int exfat_loeschen(struct exfat_vol* v, const struct exfat_obj* o) {
    if (v->nur_lesen) return -1;
    if (o->ist_wurzel) return -1;
    if (o->attr & 0x10) { uint32_t z = 0; char nm[4]; if (exfat_naechster(v, o, &z, nm, sizeof nm, 0) == 0) return -2; }
    if (satz_loeschen(v, o)) return -1;
    kette_freigeben(v, o->erster, o->ohne_fat, (uint32_t)((o->laenge + v->cl_bytes - 1) / v->cl_bytes));
    return exfat_sync(v);
}
int exfat_umbenennen(struct exfat_vol* v, const struct exfat_obj* eltern, struct exfat_obj* o, const char* neuer_name) {
    if (v->nur_lesen) return -1;
    if (o->ist_wurzel || !name_gueltig(neuer_name)) return -1;
    struct exfat_obj ordner;
    if (eltern) { ordner = *eltern; if (obj_auffrischen(v, &ordner)) return -1; }
    else { mset(&ordner, 0, sizeof ordner); ordner.erster = o->p_erster; ordner.ohne_fat = o->p_ohne_fat; ordner.laenge = o->p_laenge; ordner.ist_wurzel = o->p_wurzel; ordner.attr = 0x10; }
    if (obj_auffrischen(v, o)) return -1;
    struct exfat_obj x; if (exfat_im_ordner(v, &ordner, neuer_name, &x) == 0 && x.index != o->index) return -1;
    struct ort d = ort_eltern(o); uint8_t alt[SATZ_MAX * 32]; int na;
    if (satz_l(v, &d, o->index, alt, &na)) return -1;
    uint8_t satz[SATZ_MAX * 32]; struct exfat_obj t = *o; int n = satz_bauen(v, satz, neuer_name, o->attr, &t); if (n < 0) return -1;
    mcpy(satz + 4, alt + 4, 28);                                                    /* Attribute und Zeiten */
    mcpy(satz + 32 + 1, alt + 32 + 1, 2); mcpy(satz + 32 + 8, alt + 32 + 8, 24);   /* Flags, Laengen, erster Cluster */
    if (n <= na) {   /* passt an die alte Stelle */
        if (satz_s(v, &d, o->index, satz, n)) return -1;
        for (int i = n; i < na; i++) alt[i * 32] &= 0x7F;
        if (na > n && satz_schreiben(v, &d, o->index + (uint32_t)n, alt + n * 32, na - n, 0)) return -1;
        return 0;
    }
    uint32_t idx;
    if (platz_finden(v, &ordner, n, &idx, eltern != 0)) return -1;   /* vor dem Loeschen: bei Fehler bleibt alles */
    d = ort_von(&ordner);
    if (satz_s(v, &d, idx, satz, n)) return -1;
    if (satz_loeschen(v, o)) return -1;
    o->index = idx; o->p_erster = ordner.erster; o->p_ohne_fat = ordner.ohne_fat; o->p_laenge = ordner.laenge; o->p_wurzel = ordner.ist_wurzel;
    return 0;
}

/* ───── Verschieben, Attribute, Zeitstempel (Nov 2026) ───── */
/* o aus seinem Ordner nach ziel (anderer Ordner desselben Datentraegers) als neuer_name. Attribute, Zeiten, Laengen
 * und Cluster bleiben; erst wird der neue Eintragssatz geschrieben, dann der alte geloescht. */
int exfat_verschieben(struct exfat_vol* v, struct exfat_obj* o, const struct exfat_obj* ziel_c, const char* neuer_name) {
    if (v->nur_lesen) return -1;
    if (o->ist_wurzel || !name_gueltig(neuer_name)) return -1;
    struct exfat_obj ziel = *ziel_c, x;
    if (!(ziel.attr & 0x10)) return -1;
    if (obj_auffrischen(v, &ziel) || obj_auffrischen(v, o)) return -1;
    if (exfat_im_ordner(v, &ziel, neuer_name, &x) == 0) return -1;
    struct ort d = ort_eltern(o); uint8_t alt[SATZ_MAX * 32]; int na;
    if (satz_l(v, &d, o->index, alt, &na)) return -1;
    uint8_t satz[SATZ_MAX * 32]; struct exfat_obj t = *o; int n = satz_bauen(v, satz, neuer_name, o->attr, &t); if (n < 0) return -1;
    mcpy(satz + 4, alt + 4, 28);
    mcpy(satz + 32 + 1, alt + 32 + 1, 2); mcpy(satz + 32 + 8, alt + 32 + 8, 24);
    uint32_t idx; if (platz_finden(v, &ziel, n, &idx, 1)) { exfat_sync(v); return -1; }
    exfat_sync(v);
    struct ort zd = ort_von(&ziel);
    if (satz_s(v, &zd, idx, satz, n)) return -1;
    if (satz_loeschen(v, o)) return -1;
    o->index = idx; o->p_erster = ziel.erster; o->p_ohne_fat = ziel.ohne_fat; o->p_laenge = ziel.laenge; o->p_wurzel = ziel.ist_wurzel;
    return 0;
}
/* Attribute: Schreibgeschuetzt 0x01, Versteckt 0x02, System 0x04, Archiv 0x20 (Ordner-Bit bleibt) */
int exfat_attribute_setzen(struct exfat_vol* v, struct exfat_obj* o, uint8_t attr) {
    if (v->nur_lesen) return -1;
    if (o->ist_wurzel) return -1;
    struct ort d = ort_eltern(o); uint8_t satz[SATZ_MAX * 32]; int n;
    if (satz_l(v, &d, o->index, satz, &n)) return -1;
    uint16_t a = (uint16_t)((le16(satz + 4) & 0x10) | (attr & 0x27));
    s16(satz + 4, a); o->attr = (uint8_t)a;
    return satz_s(v, &d, o->index, satz, n);
}
/* Zeiten im FAT-Format (Datum << 16 | Zeit), 0 = unveraendert; Zugriff: auch Datum << 16 | Zeit */
int exfat_zeiten_setzen(struct exfat_vol* v, struct exfat_obj* o, uint32_t schreib, uint32_t erstellt, uint32_t zugriff) {
    if (v->nur_lesen) return -1;
    if (o->ist_wurzel) return -1;
    struct ort d = ort_eltern(o); uint8_t satz[SATZ_MAX * 32]; int n;
    if (satz_l(v, &d, o->index, satz, &n)) return -1;
    if (erstellt) { s32(satz + 8, erstellt); satz[20] = 0; satz[22] = 0; }
    if (schreib)  { s32(satz + 12, schreib); satz[21] = 0; satz[23] = 0; o->datum = (uint16_t)(schreib >> 16); o->zeit = (uint16_t)schreib; }
    if (zugriff)  { s32(satz + 16, zugriff); satz[24] = 0; }
    return satz_s(v, &d, o->index, satz, n);
}
/* Erstell- und Zugriffszeit lesen (FAT-Format) */
int exfat_zeiten_lesen(struct exfat_vol* v, const struct exfat_obj* o, uint32_t* erstellt, uint32_t* zugriff) {
    if (o->ist_wurzel) return -1;
    struct ort d = ort_eltern(o); uint8_t satz[SATZ_MAX * 32]; int n;
    if (satz_l(v, &d, o->index, satz, &n)) return -1;
    if (erstellt) *erstellt = le32(satz + 8);
    if (zugriff) *zugriff = le32(satz + 16);
    return 0;
}

/* ───── Formatieren ───── */
static uint32_t pruef32(uint32_t s, const uint8_t* d, uint32_t n, int boot) {
    for (uint32_t i = 0; i < n; i++) { if (boot && (i == 106 || i == 107 || i == 112)) continue; s = ((s & 1) ? 0x80000000u : 0) + (s >> 1) + d[i]; }
    return s;
}
/* Echte Sektorgroesse des Datentraegers fuer das naechste exfat_formatieren() (512 oder 4096 bei "4Kn"). Der Aufrufer
 * setzt sie (mkfs_formatieren, setup.c); danach steht sie wieder auf 512. Alle Werte im Bootsektor sind dann in dieser
 * Einheit, Partitionsanfang und -laenge muessen ganze Sektoren sein. Geschrieben wird weiter in 512-Byte-Einheiten. */
uint32_t exfat_format_sektor = 512;
int exfat_formatieren(int drive, uint64_t lba, uint64_t sektoren, const char* bez, uint32_t cl_bytes) {
    uint32_t bps = exfat_format_sektor; exfat_format_sektor = 512;
    uint32_t fs = 0; while ((SEK << fs) < bps && fs < 3) fs++;
    if ((SEK << fs) != bps) return -1;
    uint32_t f = 1u << fs;                       /* 512er-Einheiten je echtem Sektor */
    if (lba % f) return -1;
    sektoren -= sektoren % f;
    if (sektoren < 2048) return -1;   /* unter 1 MB nicht sinnvoll */
    if (!cl_bytes) { uint64_t mb = sektoren / 2048; cl_bytes = mb <= 256 ? 4096 : mb <= 32768 ? 32768 : 131072; }
    if (cl_bytes < bps) cl_bytes = bps;
    uint32_t shift = 0; while ((SEK << shift) < cl_bytes && shift < 16) shift++;
    if ((SEK << shift) != cl_bytes) return -1;
    uint32_t spc = 1u << shift;
    uint32_t fat_off = sektoren >= 65536 ? 2048 : 128;   /* ausgerichtet wie Windows/exfatprogs (Vielfaches von 8) */
    uint32_t cl_anzahl = (uint32_t)((sektoren - fat_off) / spc), fat_len = 0, heap = 0;
    for (int r = 0; r < 4; r++) {
        fat_len = (uint32_t)(((uint64_t)(cl_anzahl + 2) * 4 + bps - 1) / bps) * f;
        heap = fat_off + fat_len; heap = (heap + spc - 1) / spc * spc;
        if (heap >= sektoren) return -1;
        uint64_t c = (sektoren - heap) / spc; if (c > 0xFFFFFFF5u) c = 0xFFFFFFF5u;
        cl_anzahl = (uint32_t)c;
    }
    if (cl_anzahl < 8) return -1;
    uint64_t bm_bytes = (cl_anzahl + 7) / 8;
    uint32_t bm_cl = (uint32_t)((bm_bytes + cl_bytes - 1) / cl_bytes);
    const uint16_t* upc = exfat_upcase_std; int upn = (int)(sizeof exfat_upcase_std / 2); uint32_t up_bytes = (uint32_t)upn * 2;
    uint32_t up_cl = (up_bytes + cl_bytes - 1) / cl_bytes;
    uint32_t bm_erster = 2, up_erster = bm_erster + bm_cl, wurzel = up_erster + up_cl;
    if (wurzel + 1 > cl_anzahl + 2) return -1;
    uint8_t* s = ex_alloc((uint64_t)bps * 12); uint8_t* z = ex_alloc(SEK * 64); if (!s || !z) { if (s) ex_frei(s); if (z) ex_frei(z); return -1; }
    int fehler = 0;
    /* Bootbereich */
    uint8_t* b = s;
    b[0] = 0xEB; b[1] = 0x76; b[2] = 0x90; mcpy(b + 3, "EXFAT   ", 8);
    s64(b + 64, lba / f); s64(b + 72, sektoren / f); s32(b + 80, fat_off / f); s32(b + 84, fat_len / f); s32(b + 88, heap / f); s32(b + 92, cl_anzahl);
    s32(b + 96, wurzel); s32(b + 100, ex_zufall()); s16(b + 104, 0x0100); s16(b + 106, 0); b[108] = (uint8_t)(9 + fs); b[109] = (uint8_t)(shift - fs); b[110] = 1; b[111] = 0x80; b[112] = 0xFF;
    for (int i = 120; i < 510; i++) b[i] = 0xF4;   /* kein Startcode: hlt */
    b[510] = 0x55; b[511] = 0xAA;
    for (int k = 1; k <= 8; k++) { s[k * bps + bps - 2] = 0x55; s[k * bps + bps - 1] = 0xAA; }   /* erweiterte Bootsektoren: Kennung in den letzten 4 Byte */
    uint32_t sum = 0; for (int k = 0; k < 11; k++) sum = pruef32(sum, s + k * bps, bps, k == 0);
    for (uint32_t i = 0; i < bps; i += 4) s32(s + 11 * bps + i, sum);
    if (ex_schreiben_z(drive, lba, 12 * f, s) || ex_schreiben_z(drive, lba + 12 * f, 12 * f, s)) fehler = 1;
    /* FAT nullen, dann Eintraege fuer Bitmap, Tabelle und Stammordner */
    for (uint32_t i = 0; i < fat_len && !fehler; i += 64) { uint32_t n = fat_len - i < 64 ? fat_len - i : 64; if (ex_schreiben_z(drive, lba + fat_off + i, n, z)) fehler = 1; }
    uint32_t fat_ende = wurzel + 1;   /* Cluster 0..wurzel */
    for (uint32_t cl = 0; cl < fat_ende && !fehler; cl += 128) {
        mset(z, 0, SEK);
        for (uint32_t k = 0; k < 128 && cl + k < fat_ende; k++) {
            uint32_t c = cl + k, w;
            if (c == 0) w = 0xFFFFFFF8u; else if (c == 1) w = EOC;
            else if (c == up_erster - 1 || c == wurzel - 1 || c == wurzel) w = EOC;
            else w = c + 1;
            s32(z + k * 4, w);
        }
        if (ex_schreiben_z(drive, lba + fat_off + cl / 128, 1, z)) fehler = 1;
    }
    mset(z, 0, SEK * 64);
    /* Bitmap: belegte Cluster 2..wurzel, Rest frei */
    uint64_t heap_lba = lba + heap;
    for (uint32_t k = 0; k < bm_cl * spc && !fehler; k++) {
        mset(z, 0, SEK);
        uint64_t erstes_bit = (uint64_t)k * SEK * 8;
        for (uint32_t j = 0; j < SEK * 8; j++) { uint64_t bit = erstes_bit + j; if (bit < (uint64_t)(wurzel - 1)) z[j / 8] |= (uint8_t)(1u << (j % 8)); }
        if (ex_schreiben_z(drive, heap_lba + (uint64_t)(bm_erster - 2) * spc + k, 1, z)) fehler = 1;
    }
    /* Grossschreib-Tabelle (die empfohlene der Spezifikation, 5836 Byte = 12 Sektoren, passt in den 32-KB-Puffer) */
    mset(z, 0, SEK * 64);
    for (int i = 0; i < upn; i++) s16(z + i * 2, upc[i]);
    uint32_t up_sum = pruef32(0, z, up_bytes, 0);
    for (uint32_t k = 0; k < up_cl * spc && !fehler; k++) {
        static const uint8_t leer[SEK];
        const uint8_t* q = (uint64_t)k * SEK < up_bytes ? z + k * SEK : leer;
        if (ex_schreiben_z(drive, heap_lba + (uint64_t)(up_erster - 2) * spc + k, 1, q)) fehler = 1;
    }
    /* Stammordner: Bezeichnung, Bitmap, Tabelle */
    mset(z, 0, SEK * 64);
    int e = 0;
    if (bez && bez[0]) { uint8_t* q = z + e * 32; q[0] = 0x83; int l = 0; while (bez[l] && l < 11) { s16(q + 2 + l * 2, (uint8_t)bez[l]); l++; } q[1] = (uint8_t)l; e++; }
    { uint8_t* q = z + e * 32; q[0] = 0x81; q[1] = 0; s32(q + 20, bm_erster); s64(q + 24, bm_bytes); e++; }
    { uint8_t* q = z + e * 32; q[0] = 0x82; s32(q + 4, up_sum); s32(q + 20, up_erster); s64(q + 24, up_bytes); e++; }
    for (uint32_t k = 0; k < spc && !fehler; k++) if (ex_schreiben_z(drive, heap_lba + (uint64_t)(wurzel - 2) * spc + k, 1, z + (k == 0 ? 0 : SEK * 63))) fehler = 1;
    ex_frei(s); ex_frei(z);
    return fehler ? -1 : 0;
}

#if !defined(EXFAT_EXTERN) || defined(EXFAT_MIT_WERKZEUGE)   /* Bootmanager: auch Pruefen/Reparieren */
/* ScanDisk und Defragmentierung fuer exFAT (Kern und Rechnertest, nicht im Bootmanager) */
#include "exfat_werkzeuge.inc"
#endif


#if !defined(EXFAT_HOST) && !defined(EXFAT_EXTERN)
/* TRIM (Dez 2026): alle freien Cluster laut Zuordnungs-Bitmap dem Laufwerk als unbelegt melden. Vorher wird die Bitmap
 * zurueckgeschrieben. *gemeldet = Sektoren (512 Byte), die gemeldet wurden. Rueckgabe wie ata_trim() (0, -1, -2). */
int exfat_trim(struct exfat_vol* v, uint64_t* gemeldet) {
    if (gemeldet) *gemeldet = 0;
    if (!ata_trim_unterstuetzt(v->drive)) return -2;
    if (v->nur_lesen) return -1;
    if (exfat_sync(v) != 0) return -1;
    struct trim_bereich t[64]; int m = 0; uint64_t summe = 0;
    uint32_t lauf_start = 0, lauf_n = 0;
    for (uint32_t cl = 2; cl <= v->cl_anzahl + 2; cl++) {
        int frei = (cl < v->cl_anzahl + 2) && !bm_belegt(v, cl);
        if (frei) { if (!lauf_n) lauf_start = cl; lauf_n++; continue; }
        if (!lauf_n) continue;
        t[m].lba = v->lba + cl_sek(v, lauf_start);
        t[m].anzahl = (uint64_t)lauf_n << v->cl_shift;
        summe += t[m].anzahl; m++; lauf_n = 0;
        if (m == 64) { int r = ata_trim(v->drive, t, m); if (r != 0) return r; m = 0; }
    }
    if (m > 0) { int r = ata_trim(v->drive, t, m); if (r != 0) return r; }
    if (gemeldet) *gemeldet = summe;
    return 0;
}
#endif
