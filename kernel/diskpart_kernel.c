/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * diskpart_kernel.c — Kernel-Backend fuer diskpart (Kern: diskpart.c).
 * dpb_puts() steht in shell.c (dort ist die Ausgabe). Platten kommen aus blockdev.c,
 * "eingehaengt" wird ueber vfs.c entschieden.
 */
#include "diskpart_backend.h"
#include "blockdev.h"
#include "vfs.h"
#include "string.h"
#include "profil.h"

static void txt(char* d, const char* s, int max) { int n = (int)strlen(d), i = 0; while (s[i] && n < max - 1) d[n++] = s[i++]; d[n] = 0; }

int dpb_platten(struct dp_platte* out, int max) {
    int sys = vfs_laufwerk_ata_drive('C');
    int n = 0;
    for (int i = 0; i < blockdev_anzahl() && n < max; i++) {
        const struct blockdev* b = blockdev_get(i);
        if (!b) continue;
        struct dp_platte* p = &out[n++];
        int k = 0; while (b->name[k] && k < 23) { p->name[k] = b->name[k]; k++; } p->name[k] = 0;
        p->sektoren = b->sectors;
        p->sektorgroesse = b->sector_size;   /* 512 (blockdev rechnet 4Kn-Platten um) */
        p->nativ = b->nativ_sektor ? b->nativ_sektor : b->sector_size;
        p->drive = b->ata_drive;
        p->ist_system = (b->ata_drive == sys);
    }
    return n;
}

int dpb_partition_belegt(const struct dp_platte* p, uint64_t start_lba, char* grund, int max) {
    char l[32]; int n = vfs_laufwerke_auflisten(l, (int)sizeof l);
    for (int i = 0; i < n; i++) {
        if (vfs_laufwerk_ata_drive(l[i]) == p->drive && vfs_laufwerk_partition_lba(l[i]) == (int64_t)start_lba) {
            grund[0] = 0; txt(grund, "ist als Laufwerk ", max);
            char c[3] = { l[i], ':', 0 }; txt(grund, c, max);
            txt(grund, " eingehaengt (zuerst 'remove letter=", max);
            char c2[2] = { l[i], 0 }; txt(grund, c2, max); txt(grund, "')", max);
            return 1;
        }
    }
    return 0;
}

int dpb_assign(const struct dp_platte* p, uint64_t start_lba, char b, char* meld, int max) {
    if (b >= 'a' && b <= 'z') b = (char)(b - 32);
    if (b < 'A' || b > 'Z') { meld[0] = 0; txt(meld, "Ungueltiger Buchstabe.", max); return 0; }
    if (vfs_laufwerk_gemountet(b)) { meld[0] = 0; txt(meld, "Buchstabe ist schon vergeben.", max); return 0; }
    if (vfs_laufwerk_mounten(b, p->drive, start_lba) != 0) {
        meld[0] = 0; txt(meld, "Einhaengen fehlgeschlagen (kein FAT32 oder exFAT dort? Erst 'format').", max); return 0;
    }
    meld[0] = 0; txt(meld, "Laufwerk zugewiesen.", max);
    return 1;
}

int dpb_remove(char b, char* meld, int max) {
    if (b >= 'a' && b <= 'z') b = (char)(b - 32);
    if (!vfs_laufwerk_gemountet(b)) { meld[0] = 0; txt(meld, "Dieser Buchstabe ist nicht eingehaengt.", max); return 0; }
    if (b == 'C') { meld[0] = 0; txt(meld, "C: ist das Systemlaufwerk und bleibt eingehaengt.", max); return 0; }
    vfs_laufwerk_aushaengen(b);
    meld[0] = 0; txt(meld, "Laufwerk entfernt.", max);
    return 1;
}

void dpb_list_volume(void) {
    char l[32]; int n = vfs_laufwerke_auflisten(l, (int)sizeof l);
    extern void dpb_puts(const char*);
    dpb_puts("  Lw  Platte-Nr  Start-LBA\n");
    for (int i = 0; i < n; i++) {
        int d = vfs_laufwerk_ata_drive(l[i]);
        char z[64]; z[0] = ' '; z[1] = ' '; z[2] = l[i]; z[3] = ':'; z[4] = 0;
        if (d < 0) { txt(z, "  (Netz)\n", 64); dpb_puts(z); continue; }
        char num[24]; int p = 0; int v = d; char t[12]; int tl = 0; if (!v) t[tl++] = '0'; while (v) { t[tl++] = (char)('0' + v % 10); v /= 10; }
        while (tl) num[p++] = t[--tl]; num[p] = 0;
        txt(z, "  ", 64); txt(z, num, 64);
        txt(z, "         ", 64);
        int64_t s = vfs_laufwerk_partition_lba(l[i]); p = 0; tl = 0; uint64_t u = (uint64_t)s; if (!u) t[tl++] = '0'; while (u && tl < 11) { t[tl++] = (char)('0' + u % 10); u /= 10; }
        while (tl) num[p++] = t[--tl]; num[p] = 0;
        txt(z, num, 64); txt(z, "\n", 64); dpb_puts(z);
    }
}

void dpb_rescan(void) { /* Kernel: Plattenliste wird bei jedem Aufruf neu aus blockdev.c gelesen */ }

int dpb_bestaetigung(int stufe) {
    if (stufe < 1 || stufe > WARNSTUFEN_ANZAHL) return 1;
    return profil_warnstufen()->stufe[stufe - 1] ? 1 : 0;
}
