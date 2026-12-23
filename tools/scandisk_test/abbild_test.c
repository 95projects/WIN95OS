/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Rechnertest (nicht im Kernel): kernel/fat32.c + kernel/scandisk.c gegen ein FAT32-Abbild (Datei).
 *   gcc -w -std=gnu11 -DFAT32_OHNE_PORTIO -Ikernel -o /tmp/abbildtest tools/scandisk_test/abbild_test.c kernel/fat32.c kernel/scandisk.c
 *   /tmp/abbildtest ABBILD            nur pruefen (liest nur)
 *   /tmp/abbildtest ABBILD repair     pruefen, jedes Problem reparieren, FSInfo erneuern
 *   /tmp/abbildtest ABBILD abbruch    Abbruch wie im Bootmanager (Esc): muss -2 liefern und nichts schreiben
 * Gesamtlauf mit beschaedigten Abbildern und fsck.fat als Gegenprobe: tools/scandisk_test/abbild_test.sh */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "fat32.h"
#include "scandisk.h"
static FILE* img;
int ata_read_sectors(int d, uint32_t lba, uint32_t n, void* b) { (void)d; if (fseek(img, (long)lba * 512, SEEK_SET)) return -1; return fread(b, 512, n, img) == n ? 0 : -1; }
int ata_write_sectors(int d, uint32_t lba, uint32_t n, const void* b) { (void)d; if (fseek(img, (long)lba * 512, SEEK_SET)) return -1; if (fwrite(b, 512, n, img) != n) return -1; fflush(img); return 0; }
void* kmalloc(size_t n) { return malloc(n); }
void kfree(void* p) { free(p); }
void timer_lebenszeichen(void) {}
void serial_debug_print(const char* s) { (void)s; }
void serial_debug_putc(char c) { (void)c; }
struct rtc_time; void rtc_read(struct rtc_time* t) { memset(t, 0, 16); }
static int hook_n;
static void abbruch_hook(void) { if (++hook_n == 2) fat32_write_cluster(0, 0); }   /* wie fp_hook() in boot/bootmgr.c */
int main(int argc, char** argv) {
    int repair = argc > 2 && !strcmp(argv[2], "repair");
    int abbruch = argc > 2 && !strcmp(argv[2], "abbruch");
    img = fopen(argv[1], "r+b"); if (!img) { perror("open"); return 2; }
    if (fat32_mount(0, 0) != 0) { printf("MOUNT FEHLER\n"); return 2; }
    fat32_enable_write(repair);
    if (abbruch) scandisk_zwischenhalt = abbruch_hook;
    static struct scandisk_problem p[SCANDISK_MAX_PROBLEME];
    int n = scandisk_pruefen(p, SCANDISK_MAX_PROBLEME);
    printf("PROBLEME: %d\n", n);
    for (int i = 0; i < n && i < SCANDISK_MAX_PROBLEME; i++) {
        printf("  [%d] typ=%d cluster=%u laenge=%u vorg=%u gueltig=%u datei=%s  %s\n", i, p[i].typ, p[i].cluster, p[i].laenge, p[i].vorgaenger, p[i].kette_gueltig, p[i].dateiname, p[i].beschreibung);
        if (repair) printf("      repair -> %d\n", scandisk_reparieren(&p[i]));
    }
    if (repair) printf("fsinfo -> %d\n", fat32_update_fsinfo());
    fclose(img);
    return n < 0 ? 2 : 0;
}
