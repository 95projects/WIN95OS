/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Rechnertest fuer ScanDisk/Defrag auf exFAT (kernel/exfat_werkzeuge.inc).
 * gcc -DEXFAT_HOST -Ikernel tools/exfat_werkzeug_test.c -o exwt   (bindet kernel/exfat.c direkt ein: Zugriff auf Interna)
 * Aufruf: exwt <abbild> [nur_]<fall>  (nur_: Schaden nur einbauen, nicht reparieren)   Faelle: neu, pruefen, defrag, bm_frei, bm_belegt, summe, vdl, quer, kaputt, boot, alles
 * Gibt Probleme aus; "reparieren" repariert alle gefundenen und prueft nochmal. Ergebnis zusaetzlich mit fsck.exfat -n pruefen. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static FILE* f;
int ex_host_lesen(int d, uint64_t lba, uint32_t n, void* b);
int ex_host_schreiben(int d, uint64_t lba, uint32_t n, const void* b);
#include "../kernel/exfat.c"
int ex_host_lesen(int d, uint64_t lba, uint32_t n, void* b) { (void)d; fseeko(f, (off_t)lba * 512, SEEK_SET); return fread(b, 512, n, f) == n ? 0 : -1; }
int ex_host_schreiben(int d, uint64_t lba, uint32_t n, const void* b) { (void)d; fseeko(f, (off_t)lba * 512, SEEK_SET); return fwrite(b, 512, n, f) == n ? 0 : -1; }

static const char* typname(int t) {
    static const char* n[] = { "?", "VERLOREN", "BELEGT_ALS_FREI", "QUERVERWEIS", "UNGUELTIG", "KETTE_ZU_KURZ", "KETTE_ZU_LANG",
                               "SATZ_PRUEFSUMME", "SATZ_KAPUTT", "EINTRAG_VERWAIST", "GUELTIG_ZU_GROSS", "BOOT_PRUEFSUMME", "BOOT_SICHERUNG" };
    return t >= 0 && t <= 12 ? n[t] : "?";
}
static struct exfat_problem liste[256]; static int ln;
static void melde(void* c, const struct exfat_problem* p) { (void)c; if (ln < 256) liste[ln++] = *p; }
static int pruefen(struct exfat_vol* v, int zeigen) {
    ln = 0; int r = exfat_pruefen(v, 0, melde, 0);
    if (zeigen) for (int i = 0; i < ln; i++) printf("  %-17s cl %u anz %u gueltig %u vorg %u '%s'\n", typname(liste[i].typ), liste[i].cluster, liste[i].anzahl, liste[i].gueltige_cl, liste[i].vorgaenger, liste[i].name);
    return r;
}
static int alle_reparieren(struct exfat_vol* v) {
    for (int runde = 0; runde < 4; runde++) {
        int r = pruefen(v, 1); printf(" Runde %d: %d Problem(e)\n", runde, r);
        if (r <= 0) return r;
        int n = ln; struct exfat_problem kopie[256]; memcpy(kopie, liste, sizeof(liste[0]) * n);
        for (int i = 0; i < n; i++) printf("  reparieren %s -> %d\n", typname(kopie[i].typ), exfat_reparieren(v, &kopie[i]));
    }
    return pruefen(v, 1);
}
/* Inhalt: Datei i hat Byte k = (k*31 + i*7) & 0xFF */
static uint8_t muster(int i, uint64_t k) { return (uint8_t)(k * 31 + (uint64_t)i * 7); }
static int datei_pruefen(struct exfat_vol* v, const char* pfad, int i, uint64_t laenge) {
    struct exfat_obj o; if (exfat_suchen(v, pfad, &o)) { printf("  %s fehlt\n", pfad); return -1; }
    if (o.laenge != laenge) { printf("  %s Laenge %llu statt %llu\n", pfad, (unsigned long long)o.laenge, (unsigned long long)laenge); return -1; }
    static uint8_t b[65536];
    for (uint64_t p = 0; p < laenge; ) { uint32_t n = laenge - p > sizeof b ? sizeof b : (uint32_t)(laenge - p);
        if (exfat_lesen(v, &o, p, b, n) != (int)n) return -1;
        for (uint32_t k = 0; k < n; k++) if (b[k] != muster(i, p + k)) { printf("  %s falsch bei %llu\n", pfad, (unsigned long long)(p + k)); return -1; }
        p += n; }
    return 0;
}
static const uint64_t L[4] = { 300000, 517000, 40000, 1234567 };
static int alle_dateien(struct exfat_vol* v) {
    int f = 0; f |= datei_pruefen(v, "\\A.BIN", 0, L[0]); f |= datei_pruefen(v, "\\B.BIN", 1, L[1]);
    f |= datei_pruefen(v, "\\Ordner\\C mit langem Namen.bin", 2, L[2]); f |= datei_pruefen(v, "\\Ordner\\D.BIN", 3, L[3]);
    printf(" Dateiinhalte: %s\n", f ? "FEHLER" : "alle gleich"); return f;
}
static int fragmente(struct exfat_vol* v, const char* pfad) {
    struct exfat_obj o; if (exfat_suchen(v, pfad, &o)) return -1; if (o.ohne_fat) return 1;
    int fr = 1; uint32_t c = o.erster, n = (uint32_t)((o.laenge + v->cl_bytes - 1) / v->cl_bytes);
    for (uint32_t k = 1; k < n; k++) { uint32_t x = fat_l(v, c); if (x != c + 1) fr++; c = x; }
    return fr;
}
int main(int argc, char** argv) {
    if (argc < 3) return 2;
    f = fopen(argv[1], "r+b"); if (!f) return 3;
    const char* fall = argv[2];
    int nur_einbauen = !strncmp(fall, "nur_", 4); if (nur_einbauen) fall += 4;   /* nur Schaden einbauen (Test im System) */
    if (!strcmp(fall, "neu")) {
        fseeko(f, 0, SEEK_END); uint64_t sek = (uint64_t)ftello(f) / 512;
        if (exfat_formatieren(0, 0, sek, "TEST", 4096)) { printf("format fehlgeschlagen\n"); return 1; }
        struct exfat_vol* v; if (exfat_mounten(0, 0, &v)) return 1;
        struct exfat_obj w, d, o[4]; exfat_stammordner(v, &w);
        exfat_anlegen(v, &w, "A.BIN", 0, &o[0]); exfat_anlegen(v, &w, "B.BIN", 0, &o[1]);
        exfat_anlegen(v, &w, "Ordner", 1, &d);
        exfat_anlegen(v, &d, "C mit langem Namen.bin", 0, &o[2]); exfat_anlegen(v, &d, "D.BIN", 0, &o[3]);
        /* abwechselnd in 4-KB-Stuecken schreiben: jede Datei bekommt jeden vierten Cluster (fragmentiert) */
        uint8_t b[4096]; uint64_t pos[4] = { 0, 0, 0, 0 };
        for (int runde = 0; ; runde++) {
            int weiter = 0;
            for (int i = 0; i < 4; i++) {
                if (pos[i] >= L[i]) continue; weiter = 1;
                uint32_t n = L[i] - pos[i] > 4096 ? 4096 : (uint32_t)(L[i] - pos[i]);
                for (uint32_t k = 0; k < n; k++) b[k] = muster(i, pos[i] + k);
                exfat_schreiben(v, &o[i], pos[i], b, n); pos[i] += n;
            }
            if (!weiter) break;
        }
        printf("neu: Fragmente A %d B %d D %d\n", fragmente(v, "\\A.BIN"), fragmente(v, "\\B.BIN"), fragmente(v, "\\Ordner\\D.BIN"));
        exfat_freigeben(v); return 0;
    }
    struct exfat_vol* v; if (exfat_mounten(0, 0, &v)) { printf("mount fehlgeschlagen\n"); return 1; }
    /* Ort von A.BIN fuer die Schaeden */
    struct exfat_obj a, b2, w; exfat_suchen(v, "\\A.BIN", &a); exfat_suchen(v, "\\B.BIN", &b2); exfat_stammordner(v, &w);
    struct ort wo = { v->wurzel_cl, 0, 0, 1 }; uint8_t satz[SATZ_MAX * 32]; int n;
    if (!strcmp(fall, "pruefen")) { int r = pruefen(v, 1); printf("pruefen: %d\n", r); alle_dateien(v); exfat_freigeben(v); return r != 0; }
    if (!strcmp(fall, "defrag")) {
        struct exfat_defrag_status st; int r = exfat_defrag(v, &st, 0, 0);
        printf("defrag %d: geprueft %u verschoben %u cluster %u fehl %u uebersprungen %u\n", r, st.dateien_geprueft, st.dateien_verschoben, st.cluster_verschoben, st.fehlgeschlagen, st.uebersprungen);
        printf(" Fragmente A %d B %d D %d\n", fragmente(v, "\\A.BIN"), fragmente(v, "\\B.BIN"), fragmente(v, "\\Ordner\\D.BIN"));
        int p = pruefen(v, 1); printf(" pruefen danach: %d\n", p);
        int fe = alle_dateien(v); exfat_freigeben(v); return (r || p || fe) ? 1 : 0;
    }
    if (!strcmp(fall, "bm_frei")) { bm_setzen(v, a.erster, 0); }                         /* benutzt, aber frei */
    else if (!strcmp(fall, "bm_belegt")) { uint32_t c = v->cl_anzahl; bm_setzen(v, c, 1); bm_setzen(v, c - 1, 1); }   /* verloren */
    else if (!strcmp(fall, "summe")) { satz_l(v, &wo, a.index, satz, &n); satz[2] ^= 0x55; for (int i = 0; i < n; i++) ein_s(v, &wo, a.index + i, satz + i * 32); }
    else if (!strcmp(fall, "vdl")) { satz_l(v, &wo, a.index, satz, &n); s64(satz + 32 + 8, le64(satz + 32 + 24) + 5000); satz_s(v, &wo, a.index, satz, n); }
    else if (!strcmp(fall, "quer")) { uint32_t c = a.erster; for (int k = 0; k < 3; k++) c = fat_l(v, c); fat_s(v, c, b2.erster); }   /* A laeuft in B hinein */
    else if (!strcmp(fall, "kaputt")) { uint8_t e[32]; ein_l(v, &wo, b2.index, e); e[1] = 7; ein_s(v, &wo, b2.index, e); }  /* falsche Folgeeintragszahl */
    else if (!strcmp(fall, "boot")) { uint8_t s[512]; sek_l(v, 1, s); s[100] ^= 0xFF; sek_s(v, 1, s); }   /* Hauptbereich veraendert */
    else if (!strcmp(fall, "kurz")) { uint32_t c = a.erster; for (int k = 0; k < 5; k++) c = fat_l(v, c); fat_s(v, c, EOC); }   /* Kette endet zu frueh */
    else { printf("unbekannter Fall\n"); return 2; }
    exfat_sync(v);
    printf("Schaden '%s' eingebaut\n", fall);
    if (nur_einbauen) { exfat_freigeben(v); return 0; }
    int r = alle_reparieren(v);
    printf("Ergebnis nach Reparatur: %d\n", r);
    alle_dateien(v);
    exfat_freigeben(v);
    return r != 0;
}
