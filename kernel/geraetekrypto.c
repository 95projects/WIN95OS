/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#pragma GCC optimize ("O2")   /* Der Kernel wird sonst ohne -O gebaut; Ver-/Entschluesselung und PBKDF2 brauchen das */
#include "geraetekrypto.h"
#include "gkcore.h"
#include "ata.h"
#include "cpuid.h"
#include "konten.h"
#include "serial.h"
#include "string.h"

#define GK_MAX 8

struct gk_eintrag {
    int      belegt;
    int      drive;
    uint32_t start;
    uint64_t total;
    uint32_t basis;          /* erster Kopf-Sektor (FAT32 16, exFAT 24 bzw. 192); 0 = noch unbekannt */
    gk_vol   vol;            /* vol.offen = Schluessel bekannt */
};
static struct gk_eintrag g_e[GK_MAX];
int gk_aktiv;

static void gk_zaehlen(void) { int n = 0; for (int i = 0; i < GK_MAX; i++) if (g_e[i].belegt) n++; gk_aktiv = n; }

static struct gk_eintrag* finde(int drive, uint32_t start) {
    for (int i = 0; i < GK_MAX; i++) if (g_e[i].belegt && g_e[i].drive == drive && g_e[i].start == start) return &g_e[i];
    return 0;
}
static struct gk_eintrag* neu_eintrag(int drive, uint32_t start, uint64_t total) {
    struct gk_eintrag* e = finde(drive, start);
    if (!e) for (int i = 0; i < GK_MAX; i++) if (!g_e[i].belegt) { e = &g_e[i]; break; }
    if (!e) return 0;
    if (!e->belegt) { gk_null(e, sizeof *e); e->belegt = 1; e->drive = drive; e->start = start; }
    e->total = total;
    gk_zaehlen();
    return e;
}
static void loesche_eintrag(struct gk_eintrag* e) { gk_null(e, sizeof *e); gk_zaehlen(); }

/* ───────── Zufall ───────── */
static uint64_t rdtsc_(void) { uint32_t lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return ((uint64_t)hi << 32) | lo; }
static uint8_t g_pool[32]; static uint64_t g_zaehler;
static int gk_zufall_kernel(void* buf, int n) {
    uint8_t* o = (uint8_t*)buf;
    int hw = cpuid_hat_rdrand();
    while (n > 0) {
        uint8_t blk[32 + 8 * 6]; uint64_t w[6]; int k = 0;
        for (int i = 0; i < 4; i++) { uint64_t r = 0; if (hw && cpuid_rdrand64(&r)) { w[k++] = r; } else { w[k++] = konten_zufallszahl() ^ rdtsc_(); } }
        w[k++] = rdtsc_(); w[k++] = ++g_zaehler;
        for (int i = 0; i < 32; i++) blk[i] = g_pool[i];
        for (int i = 0; i < 6; i++) for (int b = 0; b < 8; b++) blk[32 + i * 8 + b] = (uint8_t)(w[i] >> (8 * b));
        gk_sha256(blk, sizeof blk, g_pool);
        int c = n > 16 ? 16 : n;                      /* nur die halbe Ausgabe herausgeben, der Rest bleibt im Pool */
        for (int i = 0; i < c; i++) o[i] = g_pool[i];
        o += c; n -= c;
        gk_sha256(g_pool, 32, g_pool);
    }
    return 0;
}

/* ───────── E/A auf die rohe Platte ───────── */
struct gk_ioctx { int drive; uint32_t start; };
static int io_rd(void* c, uint64_t rel, uint32_t n, void* buf) {
    struct gk_ioctx* x = c; uint8_t* b = buf;
    while (n) { uint32_t t = n > 64 ? 64 : n; if (ata_read_sectors_roh(x->drive, x->start + (uint32_t)rel, t, b) != 0) return -1; rel += t; n -= t; b += t * 512; }
    return 0;
}
static int io_wr(void* c, uint64_t rel, uint32_t n, const void* buf) {
    struct gk_ioctx* x = c; const uint8_t* b = buf;
    while (n) { uint32_t t = n > 64 ? 64 : n; if (ata_write_sectors_roh(x->drive, x->start + (uint32_t)rel, t, b) != 0) return -1; rel += t; n -= t; b += t * 512; }
    return 0;
}
#define MKIO_B(nm, d, s, b) struct gk_ioctx nm##_c = { d, s }; gk_io nm = { &nm##_c, io_rd, io_wr, gk_zufall_kernel, b }
#define MKIO(nm, d, s) MKIO_B(nm, d, s, 0)

int gk_zufall_aussen(void* buf, int n) { return gk_zufall_kernel(buf, n); }
void gk_datei_hash(const uint8_t* d, uint32_t n, uint8_t out[32]) { gk_datei_geheimnis(d, n, out); }

/* ───────── durchsichtiger Zugriff ───────── */
/* 0 = durchlassen, 1 = ver-/entschluesseln, 2 = sperren (verschluesseltes Laufwerk ohne offenen Schluessel/halb umgewandelt) */
static int klasse(int drive, uint64_t sektor, struct gk_eintrag** ee) {
    for (int i = 0; i < GK_MAX; i++) {
        struct gk_eintrag* e = &g_e[i];
        if (!e->belegt || e->drive != drive) continue;
        if (sektor < e->start || sektor >= (uint64_t)e->start + e->total) continue;
        uint64_t rel = sektor - e->start;
        uint32_t B = e->basis ? e->basis : GK_BASIS_FAT32;
        if (rel >= GK_HDR_A(B) && rel < GK_FREI_ENDE(B)) { *ee = e; return e->vol.offen ? 0 : 2; }   /* Kopfbereich: nur mit Schluessel beschreibbar */
        *ee = e;
        if (e->vol.offen && e->vol.kopf.zustand == GK_Z_FERTIG) return 1;
        return 2;
    }
    return 0;
}

void gk_nach_lesen(int drive, uint64_t lba, uint32_t count, void* buf) {
    uint8_t* b = buf;
    for (uint32_t i = 0; i < count; i++) {
        struct gk_eintrag* e;
        if (klasse(drive, (uint64_t)lba + i, &e) != 1) continue;
        uint64_t rel = (uint64_t)lba + i - e->start;
        gk_xts_sektor(&e->vol.xts, rel, b + i * 512, b + i * 512, 0);
    }
}

int gk_vor_schreiben(int drive, uint64_t lba, uint32_t count, const void* buf) {
    const uint8_t* b = buf;
    uint32_t i = 0;
    uint8_t tmp[8 * 512];
    while (i < count) {
        struct gk_eintrag* e; int k = klasse(drive, (uint64_t)lba + i, &e);
        uint32_t j = i + 1;
        while (j < count) { struct gk_eintrag* e2; if (klasse(drive, (uint64_t)lba + j, &e2) != k || (k && e2 != e)) break; j++; }
        if (k == 2) return -1;                                   /* gesperrt/halb umgewandelt: nichts schreiben */
        if (k == 0) { if (ata_write_sectors_roh(drive, lba + i, j - i, b + i * 512) != 0) return -1; }
        else {
            for (uint32_t s = i; s < j; ) {
                uint32_t t = j - s > 8 ? 8 : j - s;
                for (uint32_t q = 0; q < t; q++) gk_xts_sektor(&e->vol.xts, (uint64_t)lba + s + q - e->start, b + (s + q) * 512, tmp + q * 512, 1);
                if (ata_write_sectors_roh(drive, lba + s, t, tmp) != 0) return -1;
                s += t;
            }
        }
        i = j;
    }
    return 0;
}

/* ───────── Status ───────── */
static struct gk_job { int aktiv; int idx; int fehler; } g_job;     /* idx = Index in g_e */

struct gk_status gk_k_status(int drive, uint32_t start, uint64_t sektoren) {
    struct gk_status st = { GK_ST_NORMAL, 0 };
    MKIO(io, drive, start);
    gk_kopf a, b; int hb; uint32_t basis = 0;
    if (gk_kopf_lesen_b(&io, &a, &b, &hb, &basis) != GK_OK) {
        struct gk_eintrag* e = finde(drive, start);
        if (e && !g_job.aktiv) loesche_eintrag(e);               /* nicht (mehr) verschluesselt */
        return st;
    }
    struct gk_eintrag* e = neu_eintrag(drive, start, a.total ? a.total : sektoren);
    if (e) e->basis = basis;
    if (g_job.aktiv && &g_e[g_job.idx] == e) { st.code = GK_ST_LAEUFT; }
    else if (a.zustand == GK_Z_VERSCHL) st.code = GK_ST_VERSCHL_UNTERBR;
    else if (a.zustand == GK_Z_ENTSCHL) st.code = GK_ST_ENTSCHL_UNTERBR;
    else st.code = (e && e->vol.offen) ? GK_ST_OFFEN : GK_ST_GESPERRT;
    uint64_t ges = a.total > GK_LUECKE ? a.total - GK_LUECKE : 1;
    uint64_t f = (e && e->vol.offen) ? e->vol.kopf.fortschritt : a.fortschritt;
    st.prozent = (int)(f * 100 / ges);
    return st;
}

/* ───────── Aktionen ───────── */
int gk_k_einrichten(int drive, uint32_t start, uint64_t sektoren, const char* kennwort, const uint8_t* dateigeheimnis, char wieder_text[56]) {
    struct gk_eintrag* e = neu_eintrag(drive, start, sektoren);
    if (!e) return GK_E_ZUSTAND;
    MKIO(io, drive, start);
    int r = gk_einrichten(&io, &e->vol, sektoren, (const uint8_t*)kennwort, (uint32_t)strlen(kennwort), dateigeheimnis, dateigeheimnis ? 32 : 0, wieder_text);
    if (r != GK_OK) { loesche_eintrag(e); return r; }
    e->basis = gk_kopf_basis(&e->vol.kopf);
    return GK_OK;
}

static int auftrag_starten(struct gk_eintrag* e) {
    if (g_job.aktiv) return GK_E_ZUSTAND;
    g_job.aktiv = 1; g_job.idx = (int)(e - g_e); g_job.fehler = 0;
    return GK_OK;
}
int gk_k_job_starten(int drive, uint32_t start) {
    struct gk_eintrag* e = finde(drive, start);
    if (!e || !e->vol.offen || e->vol.kopf.zustand != GK_Z_VERSCHL) return GK_E_ZUSTAND;
    return auftrag_starten(e);
}
int gk_k_entschluesseln(int drive, uint32_t start) {
    struct gk_eintrag* e = finde(drive, start);
    if (!e || !e->vol.offen) return GK_E_ZUSTAND;
    MKIO_B(io, drive, start, e->basis);
    if (e->vol.kopf.zustand == GK_Z_FERTIG) { int r = gk_entschl_start(&io, &e->vol); if (r != GK_OK) return r; }
    if (e->vol.kopf.zustand != GK_Z_ENTSCHL) return GK_E_ZUSTAND;
    return auftrag_starten(e);
}

static int entsperren(int drive, uint32_t start, uint64_t sektoren, int typ, const uint8_t* s, uint32_t n) {
    struct gk_eintrag* e = neu_eintrag(drive, start, sektoren);
    if (!e) return GK_E_ZUSTAND;
    if (g_job.aktiv && &g_e[g_job.idx] == e) return GK_E_ZUSTAND;
    MKIO_B(io, drive, start, e->basis);
    gk_vol v;
    int r = gk_entsperren(&io, &v, typ, s, n);
    if (r != GK_OK) { if (!e->vol.offen && r == GK_E_KEIN_KOPF) loesche_eintrag(e); return r; }
    e->vol = v; e->total = v.kopf.total; e->basis = gk_kopf_basis(&v.kopf);
    gk_null(&v, sizeof v);
    return GK_OK;
}
int gk_k_entsperren_kennwort(int drive, uint32_t start, uint64_t sektoren, const char* kw) { return entsperren(drive, start, sektoren, GK_S_KENNWORT, (const uint8_t*)kw, (uint32_t)strlen(kw)); }
int gk_k_entsperren_wieder(int drive, uint32_t start, uint64_t sektoren, const char* text) {
    uint8_t r[16]; if (gk_wieder_lesen(text, r) != 0) return GK_E_FALSCH;
    int x = entsperren(drive, start, sektoren, GK_S_WIEDER, r, 16); gk_null(r, 16); return x;
}
int gk_k_entsperren_datei(int drive, uint32_t start, uint64_t sektoren, const uint8_t* inhalt, uint32_t n) {
    uint8_t h[32]; gk_datei_geheimnis(inhalt, n, h);
    int x = entsperren(drive, start, sektoren, GK_S_DATEI, h, 32); gk_null(h, 32); return x;
}
void gk_k_sperren(int drive, uint32_t start) {
    struct gk_eintrag* e = finde(drive, start);
    if (!e || (g_job.aktiv && &g_e[g_job.idx] == e)) return;
    gk_null(&e->vol, sizeof e->vol);
}
int gk_k_kennwort_aendern(int drive, uint32_t start, const char* kw) {
    struct gk_eintrag* e = finde(drive, start); if (!e) return GK_E_ZUSTAND;
    MKIO_B(io, drive, start, e->basis);
    return gk_kennwort_aendern(&io, &e->vol, (const uint8_t*)kw, (uint32_t)strlen(kw));
}
int gk_k_wieder_neu(int drive, uint32_t start, char wieder_text[56]) {
    struct gk_eintrag* e = finde(drive, start); if (!e) return GK_E_ZUSTAND;
    MKIO_B(io, drive, start, e->basis);
    return gk_wieder_neu(&io, &e->vol, wieder_text);
}
int gk_k_datei_setzen(int drive, uint32_t start, const uint8_t* g) {
    struct gk_eintrag* e = finde(drive, start); if (!e) return GK_E_ZUSTAND;
    MKIO_B(io, drive, start, e->basis);
    return gk_datei_setzen(&io, &e->vol, g, g ? 32 : 0);
}
int gk_k_abbrechen_einrichten(int drive, uint32_t start) {
    struct gk_eintrag* e = finde(drive, start);
    if (!e || !e->vol.offen || e->vol.kopf.zustand != GK_Z_VERSCHL || e->vol.kopf.fortschritt != 0 || g_job.aktiv) return GK_E_ZUSTAND;
    MKIO_B(io, drive, start, e->basis);
    int r = gk_kopf_loeschen(&io);
    if (r == GK_OK) loesche_eintrag(e);
    return r;
}
void gk_k_vergessen(int drive, uint32_t start, uint64_t sektoren) {
    (void)sektoren;
    struct gk_eintrag* e = finde(drive, start);
    if (e && g_job.aktiv && &g_e[g_job.idx] == e) return;
    MKIO(io, drive, start);
    gk_kopf_loeschen(&io);
    if (e) loesche_eintrag(e);
}

/* ───────── Auftrag ───────── */
static uint8_t g_puffer[GK_CHUNK * 512];
int gk_job_aktiv(void) { return g_job.aktiv; }
void gk_job_anhalten(void) { g_job.aktiv = 0; }
int gk_job_fehler(void) { return g_job.fehler; }
int gk_job_ist(int drive, uint32_t start) { return g_job.aktiv && g_e[g_job.idx].drive == drive && g_e[g_job.idx].start == start; }
int gk_job_fortschritt(int* prozent, int* verschluesseln) {
    if (!g_job.aktiv) return 0;
    struct gk_eintrag* e = &g_e[g_job.idx];
    uint64_t ges = gk_logisch_gesamt(&e->vol);
    if (prozent) *prozent = (int)(e->vol.kopf.fortschritt * 100 / (ges ? ges : 1));
    if (verschluesseln) *verschluesseln = e->vol.kopf.zustand == GK_Z_VERSCHL;
    return 1;
}
void geraetekrypto_tick(void) {
    if (!g_job.aktiv) return;
    struct gk_eintrag* e = &g_e[g_job.idx];
    if (!e->belegt) { g_job.aktiv = 0; return; }
    MKIO_B(io, e->drive, e->start, e->basis);
    int r = gk_job_schritt(&io, &e->vol, g_puffer);
    if (r == 1) return;
    g_job.aktiv = 0;
    if (r < 0) { g_job.fehler = r; serial_print(COM1, "[KRYPTO] Fehler beim Umwandeln\n"); return; }
    if (e->vol.kopf.magic[0] == 0) loesche_eintrag(e);            /* entschluesselt: Eintrag weg */
    serial_print(COM1, "[KRYPTO] Umwandeln abgeschlossen\n");
}
