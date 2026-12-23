/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Rechnertest (nicht im Kernel): ScanDisk/Defrag geben die Sperre zwischendurch frei und erkennen fremde Schreibzugriffe.
 *   gcc -w -std=gnu11 -Ikernel -o /tmp/pausetest tools/scandisk_test/pause_test.c kernel/scandisk.c kernel/defrag.c && /tmp/pausetest
 * Modell: 16 Cluster, Wurzel = Cluster 2, zwei Dateien. Erwartet: "ALLE TESTS OK". */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "fat32.h"
#include "scandisk.h"
#include "defrag.h"

#define END 0x0FFFFFFFu
#define MAXC 3100
static uint32_t fat[MAXC];
static uint8_t daten[MAXC][4096];
static uint32_t g_total = 16;
static volatile uint32_t g_zaehler;
static struct fat32_dir_entry g_eintraege[8];
static int g_eintraege_n;

uint32_t fat32_schreibzaehler(void) { return g_zaehler; }
uint32_t fat32_total_clusters_lesen(void) { return g_total; }
uint32_t fat32_root_cluster_lesen(void) { return 2; }
uint32_t fat32_next_cluster(uint32_t c) { return fat[c]; }
int fat32_set_cluster(uint32_t c, uint32_t v) { g_zaehler++; fat[c] = v; return 0; }
int fat32_read_cluster(uint32_t c, void* b) { memcpy(b, daten[c], 4096); return 0; }
int fat32_write_cluster(uint32_t c, const void* b) { g_zaehler++; memcpy(daten[c], b, 4096); return 0; }
int fat32_fat_kopien_vergleichen(uint32_t* o, int m) { return 0; }
int fat32_list_dir(uint32_t dir, int index, struct fat32_dir_entry* e) { if (dir != 2 || index >= g_eintraege_n) return -1; *e = g_eintraege[index]; return 0; }
int fat32_list_dir_ex(uint32_t dir, int index, struct fat32_dir_entry* e, uint32_t* oc, int* os) { if (oc) *oc = dir; if (os) *os = index; return fat32_list_dir(dir, index, e); }
uint32_t fat32_bytes_pro_cluster_lesen(void) { return 4096; }
int fat32_update_entry(uint32_t dir, const char* name, uint32_t start, uint32_t size) {
    g_zaehler++;
    for (int i = 0; i < g_eintraege_n; i++) { g_eintraege[i].first_cluster_low = (uint16_t)start; g_eintraege[i].first_cluster_high = 0; return 0; }
    return -1;
}
uint32_t fat32_free_chain(uint32_t s) { g_zaehler++; while (s >= 2 && s < 0x0FFFFFF8) { uint32_t n = fat[s]; fat[s] = 0; s = n; } return 0; }
void fat32_8_3_to_name(const char* n, char* o) { memcpy(o, n, 11); o[11] = 0; }
void* kmalloc(size_t n) { return malloc(n); }
void kfree(void* p) { free(p); }
void timer_lebenszeichen(void) {}

static int pausen, pause_schreibt_bei;
static void hook(void) { pausen++; if (pause_schreibt_bei && pausen == pause_schreibt_bei) g_zaehler++; }

static void neu_fs(int datei_start) {
    memset(fat, 0, sizeof fat); memset(g_eintraege, 0, sizeof g_eintraege);
    fat[2] = END;
    /* eine Datei mit 2 Clustern ab datei_start */
    fat[datei_start] = datei_start + 1; fat[datei_start + 1] = END;
    memcpy(g_eintraege[0].name, "DATEI   TXT", 11);
    g_eintraege[0].first_cluster_low = (uint16_t)datei_start; g_eintraege[0].attributes = 0x20; g_eintraege_n = 1;
    pausen = 0; pause_schreibt_bei = 0; g_zaehler = 0;
}

int main(void) {
    int ok = 1;
    static struct scandisk_problem pr[SCANDISK_MAX_PROBLEME];
    for (int i = 0; i < 4096; i++) for (int c = 0; c < 20; c++) daten[c][i] = (uint8_t)(c + i);

    /* ScanDisk auf einer grossen Kette (2500 Cluster) -> mehrere Zwischenhalte */
    g_total = 3000;
    neu_fs(3); for (uint32_t c = 3; c < 2502; c++) fat[c] = c + 1; fat[2502] = END; scandisk_zwischenhalt = hook;
    int r = scandisk_pruefen(pr, SCANDISK_MAX_PROBLEME);
    printf("ScanDisk ohne Fremdzugriff: Ergebnis %d (erwartet 0), Pausen %d (erwartet >= 2)\n", r, pausen); ok &= (r == 0 && pausen >= 2);

    neu_fs(3); for (uint32_t c = 3; c < 2502; c++) fat[c] = c + 1; fat[2502] = END; scandisk_zwischenhalt = hook; pause_schreibt_bei = 2;
    r = scandisk_pruefen(pr, SCANDISK_MAX_PROBLEME);
    printf("ScanDisk, Fremdzugriff in der 2. Pause: Ergebnis %d (erwartet -2), Pausen %d (nach dem Abbruch keine weiteren)\n", r, pausen); ok &= (r == -2 && pausen == 2);

    neu_fs(3); for (uint32_t c = 3; c < 2502; c++) fat[c] = c + 1; fat[2502] = END; scandisk_zwischenhalt = 0;
    r = scandisk_pruefen(pr, SCANDISK_MAX_PROBLEME);
    printf("ScanDisk ohne Hook: Ergebnis %d (erwartet 0)\n", r); ok &= (r == 0);
    g_total = 16;

    /* Defrag: Datei auf 5-6, Luecke 3-4 -> wird nach vorn verschoben; Hook schreibt fremd -> Abbruch */
    struct defrag_status st;
    neu_fs(5); defrag_zwischenhalt = hook; pause_schreibt_bei = 1;
    defrag_ausfuehren(&st);
    printf("Defrag mit fremdem Schreibzugriff in der Pause: abgebrochen_fremd=%u (erwartet 1), verschoben=%u\n", st.abgebrochen_fremd, st.dateien_verschoben);
    ok &= (st.abgebrochen_fremd == 1);

    neu_fs(5); defrag_zwischenhalt = hook; pause_schreibt_bei = 0;
    defrag_ausfuehren(&st);
    printf("Defrag ohne Fremdzugriff: abgebrochen_fremd=%u (erwartet 0), verschoben=%u (erwartet 1), Pausen %d\n", st.abgebrochen_fremd, st.dateien_verschoben, pausen);
    ok &= (st.abgebrochen_fremd == 0 && st.dateien_verschoben == 1 && pausen >= 1);
    ok &= (fat[3] == 4 && fat[4] == END && fat[5] == 0 && fat[6] == 0);   /* Datei liegt jetzt auf 3-4, alte Kette frei */
    ok &= (g_eintraege[0].first_cluster_low == 3);
    ok &= (memcmp(daten[3], daten[3], 1) == 0);

    neu_fs(5); defrag_zwischenhalt = 0;
    defrag_ausfuehren(&st);
    printf("Defrag ohne Hook: verschoben=%u (erwartet 1)\n", st.dateien_verschoben); ok &= (st.dateien_verschoben == 1);

    /* Regression: Datei auf 4-5, nur Cluster 3 frei. Frueher: Reservierung 3-4 zerstoerte die eigene Kette. Jetzt: nichts verschieben. */
    neu_fs(4); defrag_zwischenhalt = 0;
    defrag_ausfuehren(&st);
    printf("Defrag, Luecke kleiner als die Datei: verschoben=%u (erwartet 0), FAT[4]=%u (erwartet 5), FAT[5]=END\n", st.dateien_verschoben, fat[4]);
    ok &= (st.dateien_verschoben == 0 && fat[4] == 5 && fat[5] == END && g_eintraege[0].first_cluster_low == 4);

    /* Regression: A auf 3-4, frei 5, B auf 6-7. Frueher wurde A nach 5-6 "verschoben" und B's Kette zerstoert. */
    neu_fs(3); fat[6] = 7; fat[7] = END;
    memcpy(g_eintraege[1].name, "ZWEITE  TXT", 11); g_eintraege[1].first_cluster_low = 6; g_eintraege[1].attributes = 0x20; g_eintraege_n = 2;
    defrag_zwischenhalt = 0;
    defrag_ausfuehren(&st);
    printf("Defrag, A auf 3-4, B auf 6-7, Luecke 5: verschoben=%u, FAT[6]=%u (erwartet 7), FAT[7]=END\n", st.dateien_verschoben, fat[6]);
    ok &= (fat[6] == 7 && fat[7] == END && fat[3] == 4 && fat[4] == END);

    printf(ok ? "ALLE TESTS OK\n" : "TESTS FEHLGESCHLAGEN\n");
    return !ok;
}
