/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* tresor.c — Container-Datei als Blockgeraet (siehe tresor.h). */
#include "tresor.h"
#include "ata.h"
#include "vfs.h"
#include "ramdisk.h"
#include "mkfs_fat32.h"
#include "geraetekrypto.h"
#include "string.h"

#ifndef TR_RAND_MB
#define TR_RAND_MB 16     /* so viel bleibt auf C: mindestens frei */
#endif
#define TR_MAX_RUNS 2048
struct run { uint32_t rel; uint32_t lba; uint32_t n; };     /* Container-Sektor rel .. rel+n-1 liegt ab lba auf C: */
static struct run g_run[TR_MAX_RUNS];
static int g_nrun, g_ok;
static int g_cdrive;
static uint32_t g_sek;
static uint32_t g_dir_lba; static int g_dir_off; static uint32_t g_first, g_size;     /* Verzeichniseintrag zur Kontrolle */
static uint8_t g_nullen[65536];

const char* tresor_fehler(int r) {
    switch (r) {
        case TR_E_KEINE: return "Es gibt keinen Tresor (Datei C:\\TRESOR.W95 fehlt).";
        case TR_E_C: return "C: ist hier kein beschreibbares Startmedium (RAM-Abbild oder nicht lesbar).";
        case TR_E_PLATZ: return "Auf C: ist nicht genug freier Platz.";
        case TR_E_ANLEGEN: return "Die Tresor-Datei laesst sich nicht anlegen.";
        case TR_E_ZERSTUECKELT: return "Die Tresor-Datei ist zu stark zerstueckelt.";
        case TR_E_FORMAT: return "Das Dateisystem im Tresor laesst sich nicht anlegen.";
        case TR_E_ZU_GROSS: return "Der Tresor ist zu gross.";
        default: return "Nicht moeglich.";
    }
}
int tresor_bereit(void) { return g_ok; }
uint64_t tresor_sektoren(void) { return g_sek; }
int tresor_vorhanden(void) { return vfs_exists(TRESOR_PFAD); }

static uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t rd32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

static uint8_t g_fatbuf[512]; static uint32_t g_fatsek = 0xFFFFFFFFu;
static uint32_t g_fat_start, g_data_start, g_spc, g_root;

static uint32_t fat_next(uint32_t c) {
    uint32_t sek = g_fat_start + (c * 4) / 512;
    if (sek != g_fatsek) { if (ata_read_sectors_roh(g_cdrive, sek, 1, g_fatbuf) != 0) return 0x0FFFFFFF; g_fatsek = sek; }
    return rd32(g_fatbuf + (c * 4) % 512) & 0x0FFFFFFF;
}

int tresor_binden(uint64_t* sektoren) {
    g_ok = 0; g_nrun = 0; g_fatsek = 0xFFFFFFFFu;
    int d = vfs_laufwerk_ata_drive('C'); int64_t pl = vfs_laufwerk_partition_lba('C');
    if (d < 0 || pl < 0 || d == RAMDISK_DRIVE) return TR_E_C;
    g_cdrive = d;
    uint8_t b[512];
    if (ata_read_sectors_roh(d, (uint32_t)pl, 1, b) != 0 || rd16(b + 11) != 512) return TR_E_C;
    g_spc = b[13];
    uint32_t res = rd16(b + 14), nfat = b[16], fsz = rd32(b + 36);
    g_root = rd32(b + 44);
    if (!g_spc || !nfat || !fsz || g_root < 2) return TR_E_C;
    g_fat_start = (uint32_t)pl + res; g_data_start = g_fat_start + nfat * fsz;
    /* Wurzelverzeichnis nach TRESOR.W95 absuchen */
    uint32_t c = g_root; int gefunden = 0; uint32_t steps = 0;
    while (c >= 2 && c < 0x0FFFFFF8 && !gefunden && steps++ < 4096) {
        for (uint32_t s = 0; s < g_spc && !gefunden; s++) {
            uint32_t lba = g_data_start + (c - 2) * g_spc + s;
            if (ata_read_sectors_roh(d, lba, 1, b) != 0) return TR_E_C;
            for (int o = 0; o < 512; o += 32) {
                if (b[o] == 0) { s = g_spc; c = 0; break; }
                if (b[o] == 0xE5 || (b[o + 11] & 0x0F) == 0x0F || (b[o + 11] & 0x10)) continue;
                if (memcmp(b + o, "TRESOR  W95", 11) == 0) {
                    g_first = (uint32_t)rd16(b + o + 20) << 16 | rd16(b + o + 26); g_size = rd32(b + o + 28);
                    g_dir_lba = lba; g_dir_off = o; gefunden = 1; break;
                }
            }
        }
        if (!gefunden && c) c = fat_next(c);
    }
    if (!gefunden || g_first < 2) return TR_E_KEINE;
    uint64_t sek = g_size / 512;
    if (sek > 0xFFFFFFFFull / 2) return TR_E_ZU_GROSS;
    /* Kette in Laeufe zerlegen */
    uint32_t rel = 0; c = g_first; steps = 0;
    while (c >= 2 && c < 0x0FFFFFF8 && rel < sek) {
        if (steps++ > 8000000u) return TR_E_ZERSTUECKELT;
        uint32_t lba = g_data_start + (c - 2) * g_spc;
        uint32_t n = g_spc; if (rel + n > sek) n = (uint32_t)sek - rel;
        if (g_nrun && g_run[g_nrun - 1].lba + g_run[g_nrun - 1].n == lba && g_run[g_nrun - 1].rel + g_run[g_nrun - 1].n == rel) g_run[g_nrun - 1].n += n;
        else { if (g_nrun >= TR_MAX_RUNS) return TR_E_ZERSTUECKELT; g_run[g_nrun].rel = rel; g_run[g_nrun].lba = lba; g_run[g_nrun].n = n; g_nrun++; }
        rel += n; c = fat_next(c);
    }
    if (rel < sek) return TR_E_ANLEGEN;
    g_sek = (uint32_t)sek; g_ok = 1;
    if (sektoren) *sektoren = sek;
    return TR_OK;
}

static int lauf_suchen(uint32_t lba) {
    int lo = 0, hi = g_nrun - 1;
    while (lo <= hi) { int m = (lo + hi) / 2; if (lba < g_run[m].rel) hi = m - 1; else if (lba >= g_run[m].rel + g_run[m].n) lo = m + 1; else return m; }
    return -1;
}
static int zugriff(uint32_t lba, uint32_t n, void* buf, int schreiben) {
    if (!g_ok || (uint64_t)lba + n > g_sek) return -1;
    uint8_t* p = buf;
    while (n) {
        int r = lauf_suchen(lba); if (r < 0) return -1;
        uint32_t off = lba - g_run[r].rel, k = g_run[r].n - off; if (k > n) k = n;
        int e = schreiben ? ata_write_sectors_roh(g_cdrive, g_run[r].lba + off, k, p) : ata_read_sectors_roh(g_cdrive, g_run[r].lba + off, k, p);
        if (e != 0) return -1;
        lba += k; n -= k; p += k * 512;
    }
    return 0;
}
int tresor_read(uint32_t lba, uint32_t n, void* buf) { return zugriff(lba, n, buf, 0); }
int tresor_write(uint32_t lba, uint32_t n, const void* buf) { return zugriff(lba, n, (void*)buf, 1); }

int tresor_anlegen(uint32_t mb) {
    if (mb < 36 || mb > 4000) return TR_E_ZU_GROSS;
    uint64_t ges, frei;
    if (vfs_laufwerk_platz('C', &ges, &frei) != 0) return TR_E_C;
    if (frei < ((uint64_t)mb + TR_RAND_MB) * 1024 * 1024) return TR_E_PLATZ;
    if (vfs_exists(TRESOR_PFAD)) return TR_E_ANLEGEN;
    if (vfs_create(TRESOR_PFAD) != 0) return TR_E_ANLEGEN; 
    int fd = vfs_open(TRESOR_PFAD); if (fd < 0) { vfs_delete(TRESOR_PFAD); return TR_E_ANLEGEN; }
    for (uint32_t i = 0; i < mb * 16; i++) {
        if ((i & 63) == 0) 
        if (vfs_write(fd, g_nullen, sizeof g_nullen) != (int)sizeof g_nullen) { vfs_close(fd); vfs_delete(TRESOR_PFAD); return TR_E_PLATZ; }
    }
    vfs_close(fd);
    uint64_t sek; int r = tresor_binden(&sek); 
    if (r != TR_OK) { vfs_delete(TRESOR_PFAD); return r; }
    if (mkfs_fat32_formatieren(TRESOR_DRIVE, 0, (uint32_t)sek, "TRESOR") != 0) { g_ok = 0; vfs_delete(TRESOR_PFAD); return TR_E_FORMAT; }
    return TR_OK;
}

/* Sicherheitsnetz: aendert sich Lage/Groesse der Datei (geloescht, verschoben, ersetzt), wird der Tresor sofort gesperrt
 * und abgekoppelt, damit nie in Cluster geschrieben wird, die inzwischen anderen Dateien gehoeren. */
static void abkoppeln(void) {
    g_ok = 0;
    char l[32]; int n = vfs_laufwerke_auflisten(l, (int)sizeof l);
    for (int i = 0; i < n; i++) if (vfs_laufwerk_ata_drive(l[i]) == TRESOR_DRIVE) vfs_laufwerk_aushaengen(l[i]);
    gk_k_sperren(TRESOR_DRIVE, 0);
}
void tresor_tick(void) {
    static int z;
    if (!g_ok || ++z < 200) return;
    z = 0;
    uint8_t b[512];
    if (ata_read_sectors_roh(g_cdrive, g_dir_lba, 1, b) != 0) return;
    const uint8_t* o = b + g_dir_off;
    uint32_t first = (uint32_t)rd16(o + 20) << 16 | rd16(o + 26);
    if (o[0] == 0xE5 || memcmp(o, "TRESOR  W95", 11) != 0 || first != g_first || rd32(o + 28) != g_size) abkoppeln();
}
